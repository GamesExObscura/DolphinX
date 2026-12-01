// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/WidescreenHUD.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <set>
#include <string_view>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "Common/Contains.h"
#include "Common/Logging/Log.h"

#include "VideoCommon/BPFunctions.h"
#include "VideoCommon/BPMemory.h"
#include "VideoCommon/CPMemory.h"
#include "VideoCommon/FramebufferManager.h"
#include "VideoCommon/NativeVertexFormat.h"
#include "VideoCommon/OpcodeDecoding.h"
#include "VideoCommon/VideoCommon.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/Widescreen.h"
#include "VideoCommon/XFMemory.h"

namespace WidescreenHUD
{
namespace
{
// A 4:3 layout shown on a 16:9 screen is stretched by (16/9)/(4/3); narrowing undoes it.
constexpr float NARROW = 0.75f;

// Elements reaching this close to both sides of the screen (at +-1.0) are full-screen layers:
// backgrounds, fades, letterbox bars. Wide layouts that stop short of the edges (a menu's frame
// work drawn as one mesh) are anchored like any other element.
constexpr float SCREEN_EDGE = 0.97f;

// A layer that ends this close past the screen edge still covers just the screen; world 2D drawn
// beyond the screen (a scrolling field) reaches further.
constexpr float SCREEN_LAYER_REACH = 1.05f;

// The game's own letterbox bars (WidescreenHUDLetterboxZoom): an untextured 2D quad across the width
// from a screen edge to an inner edge this far from the centre (Jimmy Neutron Boy Genius: 0.69);
// the top and the bottom bar's inner edges match within LETTERBOX_MATCH. A hidden bar is moved to
// x = LETTERBOX_HIDE (off the screen).
constexpr float LETTERBOX_MIN_INNER = 0.5f;
constexpr float LETTERBOX_MAX_INNER = 0.95f;
constexpr float LETTERBOX_MATCH = 0.03f;
constexpr float LETTERBOX_HIDE = 4.0f;
// The zoom for the next frame's 3D (1 = none), from this frame's bars; see Frame::Reset.
float s_letterbox_zoom = 1.0f;

// A 3D layer laid over the 4:3 view (WidescreenHUDFullView) ends no further than this past its
// edges (in the view's own units).
constexpr float FULL_VIEW_REACH = 1.25f;

// SCREEN_EDGE, or a game's own value (WidescreenHUDScreenEdge) for one whose full-screen layers
// stop short of an edge (drawn for a picture a little narrower than the framebuffer).
float ScreenEdge()
{
  const float configured = g_ActiveConfig.fWidescreenHUDScreenEdge;
  return configured > 0.0f && configured < SCREEN_EDGE ? configured : SCREEN_EDGE;
}

// The GameCube's native framebuffer size.
constexpr float EFB_WIDTH = 640.0f;
constexpr float EFB_HEIGHT = 480.0f;

// Width of the last frame copied out to the video output (see NoteXFBCopy).
float s_xfb_width = EFB_WIDTH;

// The part of the framebuffer a game draws its picture in: all of it by default, less for a game
// that renders smaller and has the video output scale it up (WidescreenHUDScreenWidth/Height).
// A width of 0 follows the frames copied out (Mega Man X Collection: 512-wide menus, 256-wide
// SNES games).
float ScreenWidth()
{
  const int configured = g_ActiveConfig.iWidescreenHUDScreenWidth;
  if (configured == 0)
    return std::clamp(s_xfb_width, 64.0f, EFB_WIDTH);
  return static_cast<float>(std::clamp(configured, 64, 640));
}

float ScreenHeight()
{
  return static_cast<float>(std::clamp(g_ActiveConfig.iWidescreenHUDScreenHeight, 64, 528));
}

// The share of the screen's width a viewport must cover for a draw to count as on-screen 2D rather
// than rendering into a texture.
constexpr float MIN_VIEWPORT_SHARE = 0.85f;

// A viewport as wide as the screen but centred more than this share of the screen's width off its
// centre, and clipped by the scissor to less than WINDOW_SCISSOR_SHARE of it, is a window.
constexpr float MAX_VIEWPORT_CENTRE_SHIFT = 0.125f;
constexpr float WINDOW_SCISSOR_SHARE = 0.4f;

// How many lines a viewport may reach past the picture's height and still be the screen.
constexpr float TALL_VIEWPORT_MARGIN = 16.0f;

// Viewport origins are stored with this offset added (see XFMemory.h).
constexpr float VIEWPORT_ORIGIN_OFFSET = 342.0f;

// How close a perspective projection's aspect must be to its viewport's to count as unwidened.
constexpr float FLAT_PERSPECTIVE_TOLERANCE = 0.04f;

// A list entry of "untextured" stands for draws without a texture (a post pass's mask quads).
constexpr std::string_view UNTEXTURED = "untextured";

bool Matches(std::span<const std::string> texture_names, const std::vector<std::string>& list)
{
  if (texture_names.empty())
    return std::ranges::find(list, UNTEXTURED) != list.end();
  return std::ranges::any_of(texture_names, [&list](const std::string& texture) {
    return std::ranges::any_of(
        list, [&texture](const std::string& entry) { return texture.starts_with(entry); });
  });
}

// How much wider than drawn a backdrop listed in `list` is drawn (WidescreenHUDBackdrop), or none
// when the draw is not listed. An entry is a texture name (or "untextured") with an optional
// "*factor"; without one it is 1/NARROW, which covers what the backdrop covered in the original.
// A backdrop whose edge shows at a corner of the original picture too (hidden there by a TV's
// overscan) takes a larger factor (Mario Party 7's file-select sea).
std::optional<float> BackdropScale(std::span<const std::string> texture_names,
                                   const std::vector<std::string>& list)
{
  for (const std::string& entry : list)
  {
    const size_t star = entry.find('*');
    const std::string_view name = std::string_view(entry).substr(0, star);
    const bool listed =
        texture_names.empty() ?
            name == UNTEXTURED :
            std::ranges::any_of(texture_names,
                                [name](const std::string& texture) { return texture.starts_with(name); });
    if (!listed)
      continue;
    float factor = 1.0f / NARROW;
    if (star != std::string::npos)
    {
      const std::string_view text = std::string_view(entry).substr(star + 1);
      float value = 0.0f;
      const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
      if (result.ec == std::errc() && value >= 1.0f)
        factor = value;
    }
    return factor;
  }
  return std::nullopt;
}

// Elements closer than this (in normalized device coordinates, out of 2.0 per axis) belong
// together.
constexpr float GROUP_GAP = 0.05f;

// Overlaps thinner than this (a few pixels, in normalized device coordinates) do not put one
// element in another: tiles of neighbouring elements (two players' panels) often overlap a little.
constexpr float MIN_OVERLAP = 0.025f;

// The most elements remembered per frame for grouping.
constexpr size_t MAX_PLACED = 512;

// Primitives of one draw closer than this belong to one piece (letters of a line of text, the
// parts of a bar); pieces further apart are placed on their own.
constexpr float PIECE_GAP = 0.08f;

// A frame needs at least this many 3D scene draws to count as gameplay (see Frame::IsGameplay),
// unless the game sets its own number (WidescreenHUDMinSceneDraws).
constexpr size_t MIN_SCENE_DRAWS = 16;

size_t MinSceneDraws()
{
  const int configured = g_ActiveConfig.iWidescreenHUDMinSceneDraws;
  return configured > 0 ? static_cast<size_t>(configured) : MIN_SCENE_DRAWS;
}

// Frame copies in a row without gameplay before a menu is stretched (see Frame::StretchesMenu):
// about a sixth of a second, longer than a dip in a gameplay frame's draws.
constexpr size_t MENU_SETTLE_FRAMES = 10;

// The most pieces one batch is split into.
constexpr size_t MAX_PIECES = 32;

// How closely a piece must match a remembered tile of a full-screen layer (see Frame::m_layers).
constexpr float LAYER_MATCH = 0.01f;

// Text drawn a letter (or a word) at a time (see Frame::m_text_blocks): a piece is text-like when it
// is no taller than TEXT_MAX_HEIGHT and no wider than TEXT_MAX_ASPECT times its height (a bar is far
// wider). It belongs to a block when it is on the block's line no further than TEXT_LINE_GAP times
// its height from it (letter and word spacing; separate HUD items stand further apart), or on the
// next line no further than TEXT_LEADING times its height, overlapping the block's width.
// (Pokemon Channel draws each letter twice, shadow and letter, as padded quads 0.2 high; XGRA's
// spaced font leaves a letter's height between words.)
constexpr float TEXT_MIN_HEIGHT = 0.005f;
constexpr float TEXT_MAX_HEIGHT = 0.25f;
constexpr float TEXT_MAX_ASPECT = 6.0f;
constexpr float TEXT_LINE_GAP = 1.1f;
constexpr float TEXT_LEADING = 0.6f;
// Never further apart than this, however large the pieces (a fighting game's two health bars, each
// as wide as a word, face each other across a gap about their height: Naruto).
constexpr float TEXT_MAX_GAP = 0.08f;
constexpr float TEXT_MATCH = 0.01f;
constexpr size_t MAX_TEXT_BLOCKS = 64;

// The font a text piece comes from: a paletted texture (tex1_WxH_<data>_<palette>_<format>) without
// its data hash, so the pages of one font count as one (World Series of Poker draws "HAND RESULTS"
// from three pages sharing a palette); any other texture by its whole name.
std::string FontKind(const std::string& name)
{
  const auto is_hash = [](std::string_view s) {
    return s.size() == 16 && std::ranges::all_of(s, [](char ch) {
             return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
  };
  // tex1_ WxH _ data _ palette _ format
  const size_t a = name.find('_');
  const size_t b = a == std::string::npos ? a : name.find('_', a + 1);
  const size_t c = b == std::string::npos ? b : name.find('_', b + 1);
  const size_t d = c == std::string::npos ? c : name.find('_', c + 1);
  if (d == std::string::npos)
    return name;
  if (!is_hash(std::string_view(name).substr(b + 1, c - b - 1)) ||
      !is_hash(std::string_view(name).substr(c + 1, d - c - 1)))
  {
    return name;
  }
  return name.substr(0, b + 1) + name.substr(c + 1);
}

bool IsTextLike(const Bounds& b)
{
  const float h = b.max_y - b.min_y;
  return h >= TEXT_MIN_HEIGHT && h <= TEXT_MAX_HEIGHT && b.max_x - b.min_x <= TEXT_MAX_ASPECT * h;
}

// Whether text piece `piece` continues block `block` (same line, or the next line of a paragraph).
bool ContinuesText(const Bounds& block, const Bounds& piece)
{
  const float h = piece.max_y - piece.min_y;
  const float gap = std::min(TEXT_LINE_GAP * h, TEXT_MAX_GAP);
  const float leading = std::min(TEXT_LEADING * h, TEXT_MAX_GAP);
  const bool same_line = piece.min_y <= block.max_y && block.min_y <= piece.max_y &&
                         piece.min_x - gap <= block.max_x && block.min_x - gap <= piece.max_x;
  const bool next_line = piece.min_x <= block.max_x && block.min_x <= piece.max_x &&
                         piece.min_y - leading <= block.max_y && block.min_y - leading <= piece.max_y;
  return same_line || next_line;
}

// Copies of the EFB or XFB are named efb1_WxH_format and xfb1_WxH (see TextureCacheBase). One at
// least half the screen wide is a capture of the whole picture; a smaller one is a little render
// (a save file's thumbnail, a model preview) used as a picture in the UI, anchored like the rest.
bool IsFrameCopy(const std::string& texture_name)
{
  for (const std::string_view prefix : {"efb1_", "xfb1_"})
  {
    if (!texture_name.starts_with(prefix))
      continue;
    u32 width = 0;
    std::from_chars(texture_name.data() + prefix.size(), texture_name.data() + texture_name.size(),
                    width);
    return width >= ScreenWidth() / 2;
  }
  return false;
}

// A movie the game decodes into textures (see Frame::IsMovie) shows at least this many different
// pictures of one kind of texture, one after another, within this many frames: one at 30 frames a
// second shows four in eight frames. A menu changing its background shows two.
constexpr size_t MOVIE_FRAMES = 8;
constexpr size_t MOVIE_PICTURES = 3;

// The most recent movie pictures remembered, so one shown for several frames stays a movie (three
// YUV planes in each of the last few pictures).
constexpr size_t MAX_MOVIE_PICTURES = 16;

// A piece at least this wide and tall (in normalized device coordinates, out of 2.0 per axis) can
// be a movie: half the screen each way, so a movie shown in a smaller frame counts too.
constexpr float MOVIE_MIN_SIZE = 1.0f;

// The most large textures remembered per frame for finding movies.
constexpr size_t MAX_LARGE_TEXTURES = 16;

// A texture's name without its hashes (tex1_WxH[_m]_hash[_tlut hash]_format): what kind of texture
// it is, the same for every picture of a movie.
std::string TextureKind(std::string_view name)
{
  std::string kind;
  while (!name.empty())
  {
    const size_t end = std::min(name.find('_'), name.size());
    const std::string_view part = name.substr(0, end);
    const bool hash = part.size() == 16 && std::ranges::all_of(part, [](char ch) {
                        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                      });
    if (!hash)
    {
      if (!kind.empty())
        kind += '_';
      kind += part;
    }
    name.remove_prefix(std::min(end + 1, name.size()));
  }
  return kind;
}

bool IsFullWidthViewport()
{
  if (std::fabs(xfmem.viewport.wd) * 2.0f < MIN_VIEWPORT_SHARE * ScreenWidth())
    return false;
  // One centred well off the screen and clipped to a small box is a window, not the screen: Disney
  // Sports Football draws each play card's diagram through one, scissored to the card. (Split-screen
  // views are off-centre too, but each keeps half the screen.)
  const float centre_x = xfmem.viewport.xOrig - VIEWPORT_ORIGIN_OFFSET;
  const float scissor_width =
      static_cast<float>(bpmem.scissorBR.x) - static_cast<float>(bpmem.scissorTL.x) + 1.0f;
  return std::fabs(centre_x - ScreenWidth() / 2.0f) <= MAX_VIEWPORT_CENTRE_SHIFT * ScreenWidth() ||
         scissor_width >= WINDOW_SCISSOR_SHARE * ScreenWidth();
}

// Whether the viewport is taller than the picture: a render into a texture, never shown as drawn
// (F1 2002's 512x512 shadow map, as wide as its 512x448 picture).
bool IsTallerThanScreen()
{
  return std::fabs(xfmem.viewport.ht) * 2.0f > ScreenHeight() + TALL_VIEWPORT_MARGIN;
}

// Whether a draw lies wholly in the unused part of the framebuffer beside the picture of a game
// whose picture is narrower than it (WidescreenHUDScreenWidth), where it renders textures.
// (Elsewhere past the screen edges are elements parked off-screen, placed like the rest.)
bool IsBesideScreen(const Bounds& extent)
{
  if (ScreenWidth() >= EFB_WIDTH)
    return false;
  const float centre_x = xfmem.viewport.xOrig - VIEWPORT_ORIGIN_OFFSET;
  const float half_width = std::fabs(xfmem.viewport.wd);
  return centre_x + extent.min_x * half_width >= ScreenWidth() - 0.5f &&
         centre_x + extent.max_x * half_width <= EFB_WIDTH + 0.5f;
}

// Narrows around `anchor`: x' = anchor + (x - anchor) * NARROW.
Adjustment Pin(float anchor)
{
  return Adjustment{NARROW, anchor * (1.0f - NARROW)};
}

// A rule line running from an element out to the screen's edge (Disney Sports Soccer's score plate)
// goes with the element at its own end and still reaches the edge when the element is pinned to the
// other side. Only long thin pieces: an icon at the edge must keep its shape.
Adjustment ReachingEdge(const Adjustment& shared, const Bounds& bounds)
{
  constexpr float MIN_LINE_WIDTH = 0.75f;
  constexpr float MAX_LINE_HEIGHT = 0.1f;
  if (bounds.max_x - bounds.min_x < MIN_LINE_WIDTH || bounds.max_y - bounds.min_y > MAX_LINE_HEIGHT)
    return shared;
  const float edge = ScreenEdge();
  const auto moved = [&shared](float x) { return shared.scale * x + shared.offset; };
  float fixed = 0.0f;
  float free_end = 0.0f;
  if (bounds.max_x >= edge && bounds.min_x > -edge && moved(bounds.max_x) < bounds.max_x)
  {
    fixed = bounds.max_x;
    free_end = bounds.min_x;
  }
  else if (bounds.min_x <= -edge && bounds.max_x < edge && moved(bounds.min_x) > bounds.min_x)
  {
    fixed = bounds.min_x;
    free_end = bounds.max_x;
  }
  else
  {
    return shared;
  }
  const float scale = (fixed - moved(free_end)) / (fixed - free_end);
  return Adjustment{scale, fixed - scale * fixed};
}

bool IsNear(const Bounds& a, const Bounds& b)
{
  return a.min_x - GROUP_GAP <= b.max_x && b.min_x - GROUP_GAP <= a.max_x &&
         a.min_y - GROUP_GAP <= b.max_y && b.min_y - GROUP_GAP <= a.max_y;
}

// EFB regions copied to textures this frame and the previous one, in normalized device
// coordinates. A window of the screen inside one is being rendered for the copy, not shown.
std::vector<Bounds> s_copies;
std::vector<Bounds> s_copies_last;

// The adjustment applied to the current draw's viewport and scissor (see SetScissorAndViewport).
Adjustment s_viewport_adjustment;

// The adjustment applied to the current draw's scissor alone: whatever a draw is moved by, the
// rectangle it is clipped to moves with it.
Adjustment s_scissor_adjustment;

float EFBToNDCX(float x)
{
  return x / (ScreenWidth() / 2.0f) - 1.0f;
}

float EFBToNDCY(float y)
{
  return 1.0f - y / (ScreenHeight() / 2.0f);
}

// The part of the screen the current viewport covers.
Bounds ViewportBounds()
{
  const float centre_x = xfmem.viewport.xOrig - VIEWPORT_ORIGIN_OFFSET;
  const float centre_y = xfmem.viewport.yOrig - VIEWPORT_ORIGIN_OFFSET;
  const float half_width = std::fabs(xfmem.viewport.wd);
  const float half_height = std::fabs(xfmem.viewport.ht);
  return {EFBToNDCX(centre_x - half_width), EFBToNDCX(centre_x + half_width),
          EFBToNDCY(centre_y + half_height), EFBToNDCY(centre_y - half_height)};
}

// The part of the screen the current scissor rectangle lets through.
Bounds ScissorBounds()
{
  const float left = static_cast<float>(bpmem.scissorTL.x) - VIEWPORT_ORIGIN_OFFSET;
  const float right = static_cast<float>(bpmem.scissorBR.x) + 1.0f - VIEWPORT_ORIGIN_OFFSET;
  const float top = static_cast<float>(bpmem.scissorTL.y) - VIEWPORT_ORIGIN_OFFSET;
  const float bottom = static_cast<float>(bpmem.scissorBR.y) + 1.0f - VIEWPORT_ORIGIN_OFFSET;
  return {EFBToNDCX(left), EFBToNDCX(right), EFBToNDCY(bottom), EFBToNDCY(top)};
}

// The scissor rectangle in the current viewport's normalized device coordinates (where measured
// pieces are), whatever the screen's size.
Bounds ScissorInViewport()
{
  const float half_width = std::fabs(xfmem.viewport.wd);
  const float half_height = std::fabs(xfmem.viewport.ht);
  if (half_width < 1.0f || half_height < 1.0f)
    return {-1e30f, 1e30f, -1e30f, 1e30f};
  const float centre_x = xfmem.viewport.xOrig - VIEWPORT_ORIGIN_OFFSET;
  const float centre_y = xfmem.viewport.yOrig - VIEWPORT_ORIGIN_OFFSET;
  const float left = static_cast<float>(bpmem.scissorTL.x) - VIEWPORT_ORIGIN_OFFSET;
  const float right = static_cast<float>(bpmem.scissorBR.x) + 1.0f - VIEWPORT_ORIGIN_OFFSET;
  const float top = static_cast<float>(bpmem.scissorTL.y) - VIEWPORT_ORIGIN_OFFSET;
  const float bottom = static_cast<float>(bpmem.scissorBR.y) + 1.0f - VIEWPORT_ORIGIN_OFFSET;
  return {(left - centre_x) / half_width, (right - centre_x) / half_width,
          (centre_y - bottom) / half_height, (centre_y - top) / half_height};
}

bool Overlaps(const Bounds& a, const Bounds& b)
{
  return a.min_x < b.max_x && b.min_x < a.max_x && a.min_y < b.max_y && b.min_y < a.max_y;
}

float OverlapArea(const Bounds& a, const Bounds& b)
{
  const float width = std::min(a.max_x, b.max_x) - std::max(a.min_x, b.min_x);
  const float height = std::min(a.max_y, b.max_y) - std::max(a.min_y, b.min_y);
  return width > 0.0f && height > 0.0f ? width * height : 0.0f;
}

// Whether two elements overlap by only a sliver (see MIN_OVERLAP).
bool IsSliver(const Bounds& a, const Bounds& b)
{
  const float width = std::min(a.max_x, b.max_x) - std::max(a.min_x, b.min_x);
  const float height = std::min(a.max_y, b.max_y) - std::max(a.min_y, b.min_y);
  return width < MIN_OVERLAP || height < MIN_OVERLAP;
}

bool WasCopied(const Bounds& bounds)
{
  const auto overlaps = [&bounds](const Bounds& copy) { return Overlaps(copy, bounds); };
  return std::ranges::any_of(s_copies, overlaps) || std::ranges::any_of(s_copies_last, overlaps);
}

// How far (normalized) a draw may reach past a copied region and still lie within it.
constexpr float COPY_MARGIN = 0.01f;

// Whether a draw lies wholly within an EFB region that last frame copied to a texture more times
// than this frame has so far: work in a scratch corner of the screen for one of this frame's
// copies (The Incredibles' glow, shrunk there in steps, copying the same corner twice a frame), not
// something shown there. Once the region has had all its copies, what is drawn there is shown (the
// menu's frame corner over that scratch corner). Only for a game that sets
// WidescreenHUDScratchCopies.
bool IsInsideCopy(const Bounds& bounds)
{
  if (!g_ActiveConfig.bWidescreenHUDScratchCopies)
    return false;
  const auto same = [](const Bounds& a, const Bounds& b) {
    return std::fabs(a.min_x - b.min_x) <= COPY_MARGIN &&
           std::fabs(a.max_x - b.max_x) <= COPY_MARGIN &&
           std::fabs(a.min_y - b.min_y) <= COPY_MARGIN && std::fabs(a.max_y - b.max_y) <= COPY_MARGIN;
  };
  return std::ranges::any_of(s_copies_last, [&](const Bounds& copy) {
    const bool contains = bounds.min_x >= copy.min_x - COPY_MARGIN &&
                          bounds.max_x <= copy.max_x + COPY_MARGIN &&
                          bounds.min_y >= copy.min_y - COPY_MARGIN &&
                          bounds.max_y <= copy.max_y + COPY_MARGIN;
    if (!contains)
      return false;
    const auto is_copy = [&](const Bounds& other) { return same(copy, other); };
    return std::ranges::count_if(s_copies, is_copy) < std::ranges::count_if(s_copies_last, is_copy);
  });
}

// Logs each distinct (textures, decision) pair once, to help write a game's exception lists.
Adjustment Logged(Adjustment adjustment, const Bounds& bounds,
                  std::span<const std::string> texture_names, std::string_view why)
{
  static std::set<std::string> seen;
  // The anchor a narrowing is pinned to; see Pin.
  const float anchor =
      adjustment.IsIdentity() ? 0.0f : adjustment.offset / (1.0f - adjustment.scale);
  std::string key = fmt::format("{} {} {:.2f}", fmt::join(texture_names, ","), why, anchor);
  if (seen.insert(key).second)
  {
    INFO_LOG_FMT(VIDEO, "Widescreen HUD: [{}] x {:.2f}..{:.2f} y {:.2f}..{:.2f} -> {}{}",
                 fmt::join(texture_names, ", "), bounds.min_x, bounds.max_x, bounds.min_y,
                 bounds.max_y, why,
                 adjustment.IsIdentity() ? std::string() : fmt::format(" @ {:.2f}", anchor));
  }
  return adjustment;
}
}  // namespace

bool IsActive()
{
  return g_ActiveConfig.bWidescreenHUD && g_widescreen && g_widescreen->IsGameWidescreen() &&
         !g_ActiveConfig.bWidescreenHack;
}

bool KeepsMemoryFrames()
{
  return IsActive() && g_ActiveConfig.bWidescreenHUDMemoryFrames &&
         !g_ActiveConfig.bWidescreenHUDStretchMovies;
}

float LetterboxZoom()
{
  if (s_letterbox_zoom == 1.0f || !IsActive() || !g_ActiveConfig.bWidescreenHUDLetterboxZoom)
    return 1.0f;
  // The scene's 3D only: not a shadow map or another render into a texture.
  if (xfmem.projection.type != ProjectionType::Perspective || !IsFullWidthViewport() ||
      IsTallerThanScreen())
  {
    return 1.0f;
  }
  return s_letterbox_zoom;
}

bool NeedsTextureNames()
{
  // Always: copies of the frame are recognised by their names (see Decide).
  return IsActive();
}

bool IsFlatPerspective()
{
  // The projection's aspect (y scale over x scale) is the viewport's own shape or 4:3: it was laid
  // out for the 4:3 screen, not widened by the game's widescreen code. Games draw 3D menu panels
  // and HUD parts this way.
  if (xfmem.projection.type != ProjectionType::Perspective || !IsFullWidthViewport())
    return false;
  const float x_scale = xfmem.projection.rawProjection[0];
  const float y_scale = xfmem.projection.rawProjection[2];
  const float height = std::fabs(xfmem.viewport.ht);
  if (x_scale == 0.0f || height == 0.0f)
    return false;
  const float aspect = std::fabs(y_scale / x_scale);
  const auto close_to = [aspect](float target) {
    return std::fabs(aspect - target) <= FLAT_PERSPECTIVE_TOLERANCE * target;
  };
  // A game can lay out its menus with another aspect of its own (WidescreenHUDFlatAspects).
  return close_to(std::fabs(xfmem.viewport.wd) / height) || close_to(4.0f / 3.0f) ||
         std::ranges::any_of(g_ActiveConfig.widescreen_hud_flat_aspects, close_to);
}

// A perspective draw with the scene's widened projection.
bool IsWidenedPerspective()
{
  return xfmem.projection.type == ProjectionType::Perspective && IsFullWidthViewport() &&
         !IsFlatPerspective();
}

// WHUD-DIAG (TEST ONLY): set while a frame is dumped (see SetDumpMeasure).
bool s_dump_measure = false;

void SetDumpMeasure(bool on)
{
  s_dump_measure = on;
}

bool IsMeasured()
{
  // Widened 3D is measured only for a game listing 3D HUD models, full-view layers or backdrops,
  // to find them among it.
  return xfmem.projection.type == ProjectionType::Orthographic || IsFlatPerspective() ||
         ((!g_ActiveConfig.widescreen_hud_model.empty() ||
           !g_ActiveConfig.widescreen_hud_full_view.empty() ||
           !g_ActiveConfig.widescreen_hud_backdrop.empty() ||
           g_ActiveConfig.bWidescreenHUDFlatLayers || s_dump_measure) &&
          IsWidenedPerspective());
}

namespace
{
// A vertex's position, in view space and on screen.
struct Projected
{
  float pos[3];
  const float* row;  // its position matrix, three rows of four
  float x_view;
  float z_view;
  float x_ndc;
  float y_ndc;
};

// Orthographic: x_clip = sx * x_view + ox, y_clip = sy * y_view + oy, w = 1.
// Perspective: x_clip = sx * x_view + ox * z_view, y_clip likewise, w = -z_view.
// Returns false for a vertex behind the eye.
bool Project(const u8* vertex, u32 position_offset, u32 components, bool has_posmtx,
             u32 posmtx_offset, u32 shared_matrix, Projected* out)
{
  const auto& raw = xfmem.projection.rawProjection;
  out->pos[0] = out->pos[1] = out->pos[2] = 0.0f;
  std::memcpy(out->pos, vertex + position_offset, sizeof(float) * std::min(components, 3u));

  u32 matrix = shared_matrix;
  if (has_posmtx)
    std::memcpy(&matrix, vertex + posmtx_offset, sizeof(u32));
  const float* row = &xfmem.posMatrices[(matrix & 0x3f) * 4];
  out->row = row;

  const float* p = out->pos;
  out->x_view = row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3];
  const float y_view = row[4] * p[0] + row[5] * p[1] + row[6] * p[2] + row[7];
  out->z_view = row[8] * p[0] + row[9] * p[1] + row[10] * p[2] + row[11];
  out->x_ndc = raw[0] * out->x_view + raw[1];
  out->y_ndc = raw[2] * y_view + raw[3];
  if (xfmem.projection.type == ProjectionType::Perspective)
  {
    if (out->z_view >= -1e-6f)
      return false;
    out->x_ndc = (raw[0] * out->x_view + raw[1] * out->z_view) / -out->z_view;
    out->y_ndc = (raw[2] * y_view + raw[3] * out->z_view) / -out->z_view;
  }
  return true;
}

// Vertices per separate primitive, or 0 when a run is one connected shape.
u32 PrimitiveVertices(OpcodeDecoder::Primitive primitive)
{
  switch (primitive)
  {
  case OpcodeDecoder::Primitive::GX_DRAW_QUADS:
  case OpcodeDecoder::Primitive::GX_DRAW_QUADS_2:
    return 4;
  case OpcodeDecoder::Primitive::GX_DRAW_TRIANGLES:
    return 3;
  case OpcodeDecoder::Primitive::GX_DRAW_LINES:
    return 2;
  case OpcodeDecoder::Primitive::GX_DRAW_POINTS:
    return 1;
  default:
    return 0;
  }
}

bool IsTouching(const Bounds& a, const Bounds& b)
{
  if (a.min_x - PIECE_GAP <= b.max_x && b.min_x - PIECE_GAP <= a.max_x &&
      a.min_y - PIECE_GAP <= b.max_y && b.min_y - PIECE_GAP <= a.max_y)
  {
    return true;
  }

  // Words of one line with an icon drawn between them ("PRESS (A) TO BEGIN"), for a game that sets
  // WidescreenHUDLineGap: the same line when they share at least half the shorter one's height.
  const float line_gap = g_ActiveConfig.fWidescreenHUDLineGap;
  if (line_gap <= 0.0f)
    return false;
  const float shared = std::min(a.max_y, b.max_y) - std::max(a.min_y, b.min_y);
  const float shorter = std::min(a.max_y - a.min_y, b.max_y - b.min_y);
  return shared >= shorter * 0.5f && a.min_x - line_gap <= b.max_x && b.min_x - line_gap <= a.max_x;
}
}  // namespace

void Batch::Add(const PortableVertexDeclaration& decl, OpcodeDecoder::Primitive primitive,
                u8* vertices, u32 count)
{
  if (!decl.position.enable || decl.position.type != ComponentFormat::Float)
    return;

  // A change of vertex format or of any matrix ends the batch, so these hold for all of it.
  m_stride = decl.stride;
  m_position_offset = decl.position.offset;
  m_position_components = static_cast<u32>(decl.position.components);
  m_has_posmtx = decl.posmtx.enable;
  m_posmtx_offset = decl.posmtx.offset;
  m_shared_matrix = g_main_cp_state.matrix_index_a.PosNormalMtxIdx;

  const u32 size = PrimitiveVertices(primitive);
  for (u32 first = 0; first < count;)
  {
    const u32 n = size ? std::min(size, count - first) : count;
    u8* start = vertices + first * m_stride;
    Bounds bounds;
    for (u32 i = 0; i < n; ++i)
    {
      Projected v;
      if (!Project(start + i * m_stride, m_position_offset, m_position_components, m_has_posmtx,
                   m_posmtx_offset, m_shared_matrix, &v))
      {
        continue;
      }
      bounds.Add({v.x_ndc, v.x_ndc, v.y_ndc, v.y_ndc});
    }
    if (bounds.IsValid())
      AddPiece(bounds, {start, n});
    first += n;
  }
}

void Batch::Reset()
{
  m_pieces.clear();
}

std::string Batch::DumpVertices() const
{
  std::string out;
  for (const Piece& piece : m_pieces)
  {
    for (const Segment& segment : piece.segments)
    {
      for (u32 i = 0; i < segment.count; ++i)
      {
        Projected v;
        if (Project(segment.vertices + i * m_stride, m_position_offset, m_position_components,
                    m_has_posmtx, m_posmtx_offset, m_shared_matrix, &v))
        {
          out += fmt::format(" {:.3f},{:.3f}", (v.x_ndc + 1.0f) * 320.0f, (1.0f - v.y_ndc) * 240.0f);
        }
      }
      out += " |";
    }
  }
  return out;
}

bool Batch::IsFlatLayer() const
{
  bool any = false;
  float depth = 0.0f;
  for (const Piece& piece : m_pieces)
  {
    for (const Segment& segment : piece.segments)
    {
      for (u32 i = 0; i < segment.count; ++i)
      {
        Projected v;
        if (!Project(segment.vertices + i * m_stride, m_position_offset, m_position_components,
                     m_has_posmtx, m_posmtx_offset, m_shared_matrix, &v))
        {
          return false;
        }
        // One view depth for all of it: laid flat on the screen, whether through an identity matrix
        // or placed in the world to face the camera (Shamu's ripple tiles of the screen copy).
        if (!any)
        {
          depth = v.z_view;
          any = true;
        }
        else if (std::fabs(v.z_view - depth) > 2e-3f * std::max(1.0f, std::fabs(depth)))
        {
          return false;
        }
      }
    }
  }
  return any;
}

Bounds Batch::Extent() const
{
  Bounds extent;
  for (const Piece& piece : m_pieces)
    extent.Add(piece.bounds);
  return extent;
}

void Batch::Absorb(size_t into, size_t from)
{
  Piece& target = m_pieces[into];
  target.bounds.Add(m_pieces[from].bounds);
  target.segments.insert(target.segments.end(), m_pieces[from].segments.begin(),
                         m_pieces[from].segments.end());
  m_pieces.erase(m_pieces.begin() + from);
}

void Batch::AddPiece(const Bounds& bounds, const Segment& segment)
{
  // Join the piece it touches; growing may then make that piece touch others, which fold in.
  size_t index = m_pieces.size();
  for (size_t i = 0; i < m_pieces.size(); ++i)
  {
    if (IsTouching(m_pieces[i].bounds, bounds))
    {
      index = i;
      break;
    }
  }

  if (index == m_pieces.size())
  {
    m_pieces.push_back({bounds, {segment}});
    // Too many to tell apart (a 2D game's tile map): treat the batch as one piece.
    while (m_pieces.size() > MAX_PIECES)
      Absorb(0, m_pieces.size() - 1);
    return;
  }

  Piece& piece = m_pieces[index];
  piece.bounds.Add(bounds);
  Segment& last = piece.segments.back();
  if (last.vertices + last.count * m_stride == segment.vertices)
    last.count += segment.count;
  else
    piece.segments.push_back(segment);

  for (bool merged = true; merged;)
  {
    merged = false;
    for (size_t i = 0; i < m_pieces.size(); ++i)
    {
      if (i != index && IsTouching(m_pieces[i].bounds, m_pieces[index].bounds))
      {
        Absorb(index, i);
        if (i < index)
          --index;
        merged = true;
        break;
      }
    }
  }
}

void Batch::Shift(const Piece& piece, const Adjustment& adjustment) const
{
  Shift(piece, adjustment, -std::numeric_limits<float>::infinity(), true);
}

void Batch::Shift(const Piece& piece, const Adjustment& adjustment, float split,
                  bool towards_right) const
{
  const float sx = xfmem.projection.rawProjection[0];
  if (sx == 0.0f)
    return;
  const bool perspective = xfmem.projection.type == ProjectionType::Perspective;

  for (const Segment& segment : piece.segments)
  {
    for (u32 i = 0; i < segment.count; ++i)
    {
      u8* vertex = segment.vertices + i * m_stride;
      Projected v;
      if (!Project(vertex, m_position_offset, m_position_components, m_has_posmtx, m_posmtx_offset,
                   m_shared_matrix, &v))
      {
        continue;
      }
      if (towards_right ? v.x_ndc < split : v.x_ndc > split)
        continue;

      // The change of x in view space that moves x_ndc to scale * x_ndc + offset.
      const float ndc_change = (adjustment.scale - 1.0f) * v.x_ndc + adjustment.offset;
      const float d = ndc_change * (perspective ? -v.z_view : 1.0f) / sx;

      // Solve M * change = (d, 0, 0) for the position change, M being the matrix's 3x3 part,
      // so only x in view space moves.
      const float* r = v.row;
      float change[3] = {};
      if (m_position_components >= 3)
      {
        const float c0 = r[5] * r[10] - r[6] * r[9];
        const float c1 = r[6] * r[8] - r[4] * r[10];
        const float c2 = r[4] * r[9] - r[5] * r[8];
        const float det = r[0] * c0 + r[1] * c1 + r[2] * c2;
        if (std::fabs(det) < 1e-12f)
          continue;
        change[0] = d * c0 / det;
        change[1] = d * c1 / det;
        change[2] = d * c2 / det;
      }
      else
      {
        const float det = r[0] * r[5] - r[1] * r[4];
        if (std::fabs(det) < 1e-12f)
          continue;
        change[0] = d * r[5] / det;
        change[1] = -d * r[4] / det;
      }

      for (u32 k = 0; k < std::min(m_position_components, 3u); ++k)
        v.pos[k] += change[k];
      std::memcpy(vertex + m_position_offset, v.pos,
                  sizeof(float) * std::min(m_position_components, 3u));
    }
  }
}

bool IsSceneDraw()
{
  return xfmem.projection.type == ProjectionType::Perspective && IsFullWidthViewport() &&
         bpmem.zmode.test_enable && bpmem.zmode.update_enable && !IsFlatPerspective();
}

void NoteEFBCopy(int left, int top, int right, int bottom)
{
  // Copies of the whole picture (see IsFrameCopy) are taken every frame by some games and say
  // nothing about any one window.
  if (IsActive() && right - left < ScreenWidth() / 2)
  {
    s_copies.push_back({EFBToNDCX(static_cast<float>(left)), EFBToNDCX(static_cast<float>(right)),
                        EFBToNDCY(static_cast<float>(bottom)), EFBToNDCY(static_cast<float>(top))});
  }
}

void NoteXFBCopy(int width)
{
  if (width > 0)
    s_xfb_width = static_cast<float>(width);
}

Adjustment GetViewportAdjustment()
{
  return s_viewport_adjustment;
}

void SetViewportAdjustment(const Adjustment& adjustment)
{
  s_viewport_adjustment = adjustment;
}

Adjustment GetScissorAdjustment()
{
  return s_scissor_adjustment;
}

void SetScissorAdjustment(const Adjustment& adjustment)
{
  // A 2D view of a larger world is meant to show past the 4:3 edges: the scissor stays where the
  // game set it.
  s_scissor_adjustment = g_ActiveConfig.bWidescreenHUD2DWide ? Adjustment{} : adjustment;
}

float AdjustEFBX(const Adjustment& adjustment, float x)
{
  // x_ndc' = scale * x_ndc + offset, with x_ndc = x / (screen width / 2) - 1.
  return adjustment.scale * x +
         (1.0f - adjustment.scale + adjustment.offset) * (ScreenWidth() / 2.0f);
}

void Frame::Reset()
{
  m_layers = std::move(m_layers_seen);
  m_layers_seen.clear();
  for (const Placed& placed : m_placed)
  {
    const Group& group = m_groups[placed.group];
    if (placed.tile && !group.listed && group.tiles.min_x <= -ScreenEdge() &&
        group.tiles.max_x >= ScreenEdge())
    {
      m_layers.push_back(placed.bounds);
    }
  }

  // Letterbox zoom for the next frame (WidescreenHUDLetterboxZoom): both bars, as far from the
  // centre, zoom the 3D so the band between them fills the screen. A present with nothing drawn (a
  // 30 fps game shows each picture twice) keeps the zoom it had.
  if (m_scene_draws > 0 || m_letterbox_top > 0.0f || m_letterbox_bottom > 0.0f)
  {
    const bool bars = m_letterbox_top > 0.0f && m_letterbox_bottom > 0.0f &&
                      std::fabs(m_letterbox_top - m_letterbox_bottom) <= LETTERBOX_MATCH;
    s_letterbox_zoom = bars ? 2.0f / (m_letterbox_top + m_letterbox_bottom) : 1.0f;
  }
  m_letterbox_top = 0.0f;
  m_letterbox_bottom = 0.0f;

  // Text blocks for the next frame. A present with nothing drawn (a 30 fps game shows each picture
  // twice) keeps last frame's.
  if (m_scene_draws > 0 || !m_text_blocks_seen.empty() || !m_placed.empty())
    m_text_blocks = std::move(m_text_blocks_seen);
  m_text_blocks_seen.clear();

  // Gameplay as IsGameplay sees it: a frame showing a listed screen (a pause or a menu over 3D)
  // is not, however much 3D it draws.
  if (m_scene_draws >= MinSceneDraws() && !m_screen_drawn && !m_screen_drawn_last)
    m_frames_without_gameplay = 0;
  else if (m_frames_without_gameplay < MENU_SETTLE_FRAMES)
    ++m_frames_without_gameplay;

  m_screen_drawn_last = m_screen_drawn;
  m_screen_drawn = false;
  m_picture_drawn_last = m_picture_drawn;
  m_picture_drawn = false;
  m_large_history.insert(m_large_history.begin(), std::move(m_large_textures));
  if (m_large_history.size() > MOVIE_FRAMES - 1)
    m_large_history.pop_back();
  m_large_textures.clear();
  m_prev_scene_draws = m_scene_draws;
  m_scene_draws = 0;
  m_covers.clear();
  m_placed.clear();
  m_groups.clear();
  s_copies_last = std::move(s_copies);
  s_copies.clear();
}

bool Frame::IsGameplay() const
{
  // Edge pins suit a HUD over gameplay. Anywhere else (menus, 3D items on a 2D background, a few
  // 3D models on a screen) 2D is often laid out against 3D parts, which a widescreen code keeps
  // at their 4:3 places around the centre, so everything stays centred.
  // The previous frame counts too: a background or sky drawn before this frame's 3D belongs to
  // gameplay as much as the HUD drawn after it.
  return std::max(m_scene_draws, m_prev_scene_draws) >= MinSceneDraws() && !m_screen_drawn &&
         !m_screen_drawn_last;
}

bool Frame::StretchesMenu() const
{
  // A menu fills the wide screen as the 4:3 screen stretched to it, unless it shows a 4:3 picture
  // the game lists (a title, a loading picture), which keeps its shape with the rest of its frame.
  // Only once no gameplay frame has been seen for a while: gameplay that draws less 3D for a frame
  // or two, or copies its picture out twice a frame (Backyard Baseball: the second copy sees no
  // scene draws), would otherwise draw its next frame's first 3D (the sky) unwidened. A frame that
  // is not gameplay before that keeps the layout it had before menus were stretched.
  return g_ActiveConfig.bWidescreenHUDStretchMenus && !IsGameplay() &&
         m_frames_without_gameplay >= MENU_SETTLE_FRAMES && !m_picture_drawn &&
         !m_picture_drawn_last;
}

bool Frame::IsMovie(const Bounds& bounds, std::span<const std::string> texture_names)
{
  // A movie decoded into textures (Carmen Sandiego's intro: three new YUV planes every frame) is a
  // 4:3 picture like a listed one, but its textures can't be listed. It is told by what it does:
  // a large piece whose texture of one kind holds a different picture frame after frame. Copies
  // of the rendered frame change every frame too but are pictures of the game itself.
  if (bounds.max_x - bounds.min_x < MOVIE_MIN_SIZE || bounds.max_y - bounds.min_y < MOVIE_MIN_SIZE)
    return false;
  bool movie = false;
  for (const std::string& name : texture_names)
  {
    if (name.starts_with("efb") || name.starts_with("xfb"))
      continue;
    std::string kind = TextureKind(name);
    // A picture already taken for one is shown again (a movie at 30 frames a second, or holding
    // its last picture).
    if (Common::Contains(m_movie_pictures, name))
    {
      movie = true;
    }
    else
    {
      // Oldest frame first: the frames that brought a picture of this kind not shown earlier in
      // the window. Different textures of one kind drawn together (a menu's panels) come in one
      // frame and stay; a movie brings a new one in frame after frame and never shows one again.
      std::vector<std::string_view> shown;
      size_t changes = 0;
      for (auto it = m_large_history.rbegin(); it != m_large_history.rend(); ++it)
      {
        const bool before = !shown.empty();
        bool brought = false;
        for (const auto& [seen_kind, seen_name] : *it)
        {
          if (seen_kind == kind && !Common::Contains(shown, seen_name))
          {
            brought = true;
            shown.push_back(seen_name);
          }
        }
        if (brought && before)
          ++changes;
      }
      if (changes + 2 >= MOVIE_PICTURES && !Common::Contains(shown, name))
      {
        movie = true;
        if (m_movie_pictures.size() >= MAX_MOVIE_PICTURES)
          m_movie_pictures.erase(m_movie_pictures.begin());
        m_movie_pictures.push_back(name);
      }
    }
    const bool known = std::ranges::any_of(
        m_large_textures, [&name](const auto& seen) { return seen.second == name; });
    if (!known && m_large_textures.size() < MAX_LARGE_TEXTURES)
      m_large_textures.emplace_back(std::move(kind), name);
  }
  return movie;
}

const Frame::Placed* Frame::FindGroup(const Bounds& bounds, const Adjustment* own,
                                      bool* overlapping, bool beside_only) const
{
  // A letter of a text block: only what it would be placed like anyway (the letters before it).
  if (beside_only && own)
  {
    if (overlapping)
      *overlapping = false;
    for (auto it = m_placed.rbegin(); it != m_placed.rend(); ++it)
    {
      if (IsNear(it->bounds, bounds) && it->adjustment == *own)
        return &*it;
    }
    return nullptr;
  }

  // The element overlapping it most (a box holding text, a device holding a portrait) wins: an
  // element can touch several groups at once, and which of those happen to be shown must not
  // move it. Without an overlap it joins the latest element beside it, but only one it would be
  // pinned like anyway (a counter beside its icon), so a bar touching a centred timer still keeps
  // to its edge. A sliver of overlap counts for less than that: two players' panels overlap a
  // little where they meet, but a panel belongs with the tile beside it. With nothing beside it,
  // the sliver still joins (letters of a line of text overlap their neighbours).
  const Placed* best = nullptr;
  float best_area = 0.0f;
  const Placed* beside = nullptr;
  const Placed* sliver = nullptr;
  float sliver_area = 0.0f;
  for (auto it = m_placed.rbegin(); it != m_placed.rend(); ++it)
  {
    if (!IsNear(it->bounds, bounds))
      continue;
    const float area = OverlapArea(it->bounds, bounds);
    if (area > 0.0f && IsSliver(it->bounds, bounds))
    {
      if (area > sliver_area)
      {
        sliver = &*it;
        sliver_area = area;
      }
    }
    else if (area > best_area)
    {
      best = &*it;
      best_area = area;
      continue;
    }
    if (!beside && (!own || it->adjustment == *own))
      beside = &*it;
  }
  if (!best && !beside)
    best = sliver;
  if (overlapping)
    *overlapping = best != nullptr;
  return best ? best : beside;
}

Adjustment Frame::DecideWindow(std::span<const std::string> texture_names)
{
  // A window of the screen (a portrait in a HUD device, a model preview) holds its own 4:3
  // picture. It only moves with a 2D element it sits in or beside, so renders made to be copied
  // into a texture are never disturbed; those are also skipped by the region they were copied
  // from. A window scissored to less than its viewport (Disney Sports Football's play-card diagrams:
  // a full-width viewport cut to the card) is where the scissor lets it through.
  Bounds bounds = ViewportBounds();
  const Bounds scissor = ScissorBounds();
  if (Overlaps(bounds, scissor))
  {
    bounds = {std::max(bounds.min_x, scissor.min_x), std::min(bounds.max_x, scissor.max_x),
              std::max(bounds.min_y, scissor.min_y), std::min(bounds.max_y, scissor.max_y)};
  }
  if (WasCopied(bounds))
    return {};
  // A game can draw a HUD viewport before its surrounding artwork. There is no
  // placed group to follow yet (Hit & Run's 3D radar), so an opt-in rule puts the
  // visible viewport at the same centred 4:3 shape as the rest of its HUD.
  // Render-to-texture scratch regions were excluded above.
  if (g_ActiveConfig.bWidescreenHUDCenterWindows)
  {
    Adjustment centred = Pin(0.0f);
    centred.viewport = true;
    return Logged(centred, bounds, texture_names, "centre (listed HUD windows)");
  }
  const Placed* group = FindGroup(bounds, nullptr);
  if (!group || group->adjustment.IsIdentity())
    return {};
  Adjustment shared = group->adjustment;
  shared.viewport = true;
  return Logged(shared, bounds, texture_names, "window with group");
}

Adjustment Frame::Decide(Batch& batch, std::span<const std::string> texture_names)
{
  m_covers.clear();
  if (!IsActive())
    return {};
  if (IsTallerThanScreen())
    return Logged({}, ViewportBounds(), texture_names, "as drawn (taller than the screen)");
  if (!IsFullWidthViewport())
    return DecideWindow(texture_names);

  // In a stretched menu the widened 3D (a character model, a 3D panel) is drawn at the game's own
  // framing, so it stays where the menu's 2D, stretched with it, was laid out around it. Not in a
  // pause over gameplay (a listed overlay), whose scene stays widened behind the stretched 2D.
  if (StretchesMenu() && IsWidenedPerspective() && !m_screen_drawn && !m_screen_drawn_last)
  {
    // A listed textured backdrop is as wide in a menu as in any other frame (WidescreenHUDBackdrop).
    const std::optional<float> backdrop =
        texture_names.size() == 1 ?
            BackdropScale(texture_names, g_ActiveConfig.widescreen_hud_backdrop) :
            std::nullopt;
    return Logged({backdrop.value_or(1.0f / NARROW), 0.0f}, ViewportBounds(), texture_names,
                  backdrop ? "stretch (backdrop, menu)" : "unwidened (menu)");
  }

  if (batch.IsEmpty() || !IsMeasured())
    return {};

  const auto& c = g_ActiveConfig;
  const Bounds extent = batch.Extent();

  // The game's own letterbox bars (WidescreenHUDLetterboxZoom): hidden, and noted so the next
  // frame's 3D is zoomed to fill the screen with the band between them (see Frame::Reset).
  if (c.bWidescreenHUDLetterboxZoom && texture_names.empty() &&
      xfmem.projection.type == ProjectionType::Orthographic && extent.min_x <= -SCREEN_EDGE &&
      extent.max_x >= SCREEN_EDGE)
  {
    if (extent.max_y >= SCREEN_EDGE && extent.min_y >= LETTERBOX_MIN_INNER &&
        extent.min_y <= LETTERBOX_MAX_INNER)
    {
      m_letterbox_top = extent.min_y;
      return Logged({0.0f, LETTERBOX_HIDE}, extent, texture_names, "hidden (letterbox bar)");
    }
    if (extent.min_y <= -SCREEN_EDGE && -extent.max_y >= LETTERBOX_MIN_INNER &&
        -extent.max_y <= LETTERBOX_MAX_INNER)
    {
      m_letterbox_bottom = -extent.max_y;
      return Logged({0.0f, LETTERBOX_HIDE}, extent, texture_names, "hidden (letterbox bar)");
    }
  }

  // Never shown (Shark Tale's newspaper column backing): moved inwards it would appear.
  if (IsBesideScreen(extent))
    return Logged({}, extent, texture_names, "as drawn (beside the screen)");

  // A stretched menu whose art keeps its shape (WidescreenHUDMenuKeepShape): judged by the whole
  // draw, so the tiles of a backdrop (NHL Hitz Pro's swirl, drawn as one batch of quads reaching
  // past the screen) stretch together, and everything else sits at its 4:3 shape in the middle.
  if (c.bWidescreenHUDMenuKeepShape && StretchesMenu())
  {
    if (extent.min_x <= -ScreenEdge() && extent.max_x >= ScreenEdge())
      return Logged({}, extent, texture_names, "stretch (menu layer)");
    return Logged(Pin(0.0f), extent, texture_names, "centre (menu, shape kept)");
  }

  // Only over gameplay: a menu's frame drawn over the scratch corner is centred with the rest of
  // the menu, which covers what the corner was used for.
  if (IsGameplay() && IsInsideCopy(extent))
    return Logged({}, extent, texture_names, "as drawn (inside a copied region)");

  // A game that draws a texture in 2D at the start of each gameplay frame (a shadow map), copies
  // it and clears the screen before drawing the scene keeps those draws as they are.
  if (c.bWidescreenHUDPreScene && m_scene_draws == 0 && m_prev_scene_draws >= MinSceneDraws())
    return Logged({}, extent, texture_names, "as drawn (before the scene)");

  // A 3D HUD model drawn with the scene's widened projection (a spinning gadget in a HUD lens)
  // is where the game put it on the 4:3 screen once the widening is undone. It is placed from
  // there like a 2D element, so it stays in the frame it sits in, and moved through its
  // projection. Other widened 3D is the scene and is left alone.
  if (IsWidenedPerspective())
  {
    // A layer the game laid over its whole 4:3 view (a pause dim), which the widened projection
    // drew over the middle only: undoing the widening spreads it over the width. Scene geometry
    // with the same texture (a floor) reaches far past the view and is left alone.
    if (Matches(texture_names, c.widescreen_hud_full_view) &&
        extent.min_x <= -NARROW * ScreenEdge() && extent.max_x >= NARROW * ScreenEdge() &&
        extent.min_y <= -ScreenEdge() && extent.max_y >= ScreenEdge() &&
        extent.min_x >= -NARROW * FULL_VIEW_REACH && extent.max_x <= NARROW * FULL_VIEW_REACH &&
        extent.min_y >= -FULL_VIEW_REACH && extent.max_y <= FULL_VIEW_REACH)
    {
      return Logged({1.0f / NARROW, 0.0f}, extent, texture_names, "stretch (full view)");
    }
    // A backdrop the game sized for its 4:3 view (Mario Party 7: the intro's sky quad, the sailing
    // shot's sky dome, the title's starry background): the widened projection shows past its
    // edges, black corners where it ends. A listed draw made with that texture alone and spanning
    // both 4:3 edges is stretched over the width, so it covers what it covered in the original (a
    // model using the texture with others is not a backdrop). An untextured one must also end
    // between the 4:3 view's edges and a little beyond them: other untextured geometry (a floor)
    // reaches far past the view.
    const std::optional<float> backdrop = BackdropScale(texture_names, c.widescreen_hud_backdrop);
    if (backdrop && texture_names.size() <= 1 && extent.min_x <= -NARROW * ScreenEdge() &&
        extent.max_x >= NARROW * ScreenEdge() &&
        (!texture_names.empty() ||
         (extent.min_x >= -NARROW * FULL_VIEW_REACH && extent.max_x <= NARROW * FULL_VIEW_REACH)))
    {
      return Logged({*backdrop, 0.0f}, extent, texture_names, "stretch (backdrop)");
    }
    // A game that draws its whole 2D layer with the scene's camera (Shamu's Deep Sea Adventures: the
    // screen clear, bloom tiles in the corners, letterbox bars, HUD and text): the widening squeezed
    // it into the middle, leaving the sides undrawn. A draw whose vertices all sit at one view depth
    // and that stays inside the 4:3 view is un-widened when it covers the view's width or is a
    // listed screen copy (WidescreenHUDStretch); another one that is not depth-tested is un-widened
    // and placed like 2D. Scene geometry has depth, and its flat sprites are depth-tested.
    if (c.bWidescreenHUDFlatLayers && extent.min_x >= -NARROW * FULL_VIEW_REACH &&
        extent.max_x <= NARROW * FULL_VIEW_REACH && batch.IsFlatLayer())
    {
      const bool covers_view =
          extent.min_x <= -NARROW * ScreenEdge() && extent.max_x >= NARROW * ScreenEdge();
      if (covers_view || Matches(texture_names, c.widescreen_hud_stretch))
        return Logged({1.0f / NARROW, 0.0f}, extent, texture_names, "unwidened (flat layer)");
      if (!bpmem.zmode.test_enable)
      {
        Bounds laid_out = extent;
        laid_out.min_x /= NARROW;
        laid_out.max_x /= NARROW;
        const Adjustment placed = DecidePiece(laid_out, texture_names);
        return {placed.scale / NARROW, placed.offset};
      }
    }
    if (texture_names.empty() || !Matches(texture_names, c.widescreen_hud_model) ||
        (c.bWidescreenHUDModelOverlays && bpmem.zmode.test_enable))
    {
      return {};
    }
    Bounds laid_out = extent;
    laid_out.min_x /= NARROW;
    laid_out.max_x /= NARROW;
    const Adjustment placed = DecidePiece(laid_out, texture_names);
    return {placed.scale / NARROW, placed.offset};
  }

  // Texture rules apply to the whole draw.

  // A box the game ran off one edge of its 4:3 screen (Mario Party 7's dialogue box, whose art has
  // no end cap on that side), kept at its 4:3 width by a widescreen code that places the 2D itself:
  // the half towards that edge moves out so it runs off the wide screen's edge as far as it did,
  // stretching only the box's plain middle; the end cap on the other side keeps its shape.
  if (Matches(texture_names, c.widescreen_hud_past_edge))
  {
    const bool right = extent.max_x > NARROW && extent.min_x > -NARROW;
    const bool left = extent.min_x < -NARROW && extent.max_x < NARROW;
    if (right || left)
    {
      const float far_end = right ? extent.max_x : extent.min_x;
      const Adjustment out{1.0f, far_end / NARROW - far_end};
      for (const Batch::Piece& piece : batch.m_pieces)
        batch.Shift(piece, out, (piece.bounds.min_x + piece.bounds.max_x) * 0.5f, right);
      return Logged({}, extent, texture_names, "past the edge (listed)");
    }
    // A box that ran off both edges (Mario Party 7's intro captions): the code's squeeze about the
    // centre is undone, so it runs off both wide edges as it did off the 4:3 ones.
    if (extent.min_x < -NARROW && extent.max_x > NARROW)
      return Logged({1.0f / NARROW, 0.0f}, extent, texture_names, "past both edges (listed)");
  }

  // A full-screen picture a widescreen code that places the 2D itself squeezed to the 4:3 area
  // (Mario Party 7's boot logos at x +-0.75, side bars beside them): widened back to the full width.
  if (Matches(texture_names, c.widescreen_hud_fill) && extent.min_x <= -NARROW * ScreenEdge() &&
      extent.max_x >= NARROW * ScreenEdge() && extent.max_x - extent.min_x <= 2.0f * NARROW + 0.02f)
  {
    return Logged({1.0f / NARROW, 0.0f}, extent, texture_names, "fill (listed)");
  }

  // "top:" limits a stretch exception to draws wholly above the screen centre.
  // The Urbz shares its dialogue skin/font with the bottom gameplay HUD: stretch
  // the top dialogue to keep its screen-space sparkle aligned, preserving the HUD.
  const bool stretch_top = extent.min_y >= 0.0f &&
      std::ranges::any_of(texture_names, [&c](const std::string& texture) {
        return std::ranges::any_of(c.widescreen_hud_stretch, [&texture](const std::string& entry) {
          return entry.starts_with("top:") && texture.starts_with(std::string_view(entry).substr(4));
        });
      });
  if (Matches(texture_names, c.widescreen_hud_stretch) || stretch_top)
    return Logged({}, extent, texture_names, "stretch (listed)");

  // A 2D game whose screen is a view of a larger world (Four Swords Adventures' field): kept at
  // its shape around the centre, the picture shows past the 4:3 edges what the game drew there.
  // A layer covering exactly the screen (fog, a dim, letterbox bars) fills the 16:9 width.
  if (c.bWidescreenHUD2DWide)
  {
    const bool covers_screen = extent.min_x <= -ScreenEdge() && extent.max_x >= ScreenEdge() &&
                               extent.min_x > -SCREEN_LAYER_REACH &&
                               extent.max_x < SCREEN_LAYER_REACH;
    if (covers_screen)
      return Logged({}, extent, texture_names, "stretch (2D view: screen layer)");
    return Logged(Pin(0.0f), extent, texture_names, "centre (2D view)");
  }

  if (!texture_names.empty())
  {
    // A copy of the rendered frame drawn back in 2D (pause screens, transitions, blur) holds the
    // widescreen picture already, so it stays at the width it was captured at.
    if (!Matches(texture_names, c.widescreen_hud_screen) &&
        std::ranges::any_of(texture_names, IsFrameCopy))
    {
      return Logged({}, extent, texture_names, "stretch (frame copy)");
    }
  }

  std::vector<Adjustment> choices;
  choices.reserve(batch.m_pieces.size());
  for (const Batch::Piece& piece : batch.m_pieces)
    choices.push_back(DecidePiece(piece.bounds, texture_names));

  // One place for everything: move the whole draw through its projection.
  if (std::ranges::all_of(choices, [&](const Adjustment& a) { return a == choices.front(); }))
    return choices.front();

  // Pieces going to different places: move each piece's vertices.
  for (size_t i = 0; i < choices.size(); ++i)
  {
    if (!choices[i].IsIdentity())
      batch.Shift(batch.m_pieces[i], choices[i]);
  }
  return {};
}

Adjustment Frame::DecidePiece(const Bounds& bounds, std::span<const std::string> texture_names)
{
  const auto& c = g_ActiveConfig;
  const float centre = (bounds.min_x + bounds.max_x) * 0.5f;

  // Full-width results are not recorded: everything sits on a background, so joining one would
  // put the whole screen in one group.
  const auto stretch = [&](std::string_view why) { return Logged({}, bounds, texture_names, why); };
  // Records the piece in `group` (a new one if none) and returns its adjustment. `tile`: it starts
  // the group or joins it edge to edge.
  const auto place = [&](Adjustment adjustment, std::string_view why,
                         std::optional<size_t> group = std::nullopt, bool listed = false,
                         bool tile = true) {
    if (m_placed.size() < MAX_PLACED)
    {
      if (!group)
      {
        group = m_groups.size();
        m_groups.push_back({bounds, listed});
      }
      Group& joined = m_groups[*group];
      if (tile)
        joined.tiles.Add(bounds);
      joined.listed = joined.listed || listed;
      m_placed.push_back({bounds, adjustment, *group, tile});
    }
    return Logged(adjustment, bounds, texture_names, why);
  };

  const auto listed = [&](Adjustment adjustment, std::string_view why) {
    return place(adjustment, why, std::nullopt, true);
  };
  if (!texture_names.empty() && Matches(texture_names, c.widescreen_hud_picture))
  {
    m_picture_drawn = true;
    if (bounds.min_x <= -ScreenEdge() && bounds.max_x >= ScreenEdge())
      m_covers.push_back({bounds, Pin(0.0f), true});
    return listed(Pin(0.0f), "keep shape (listed picture)");
  }
  if (!texture_names.empty() && Matches(texture_names, c.widescreen_hud_screen))
  {
    m_screen_drawn = true;
    if (StretchesMenu())
      return stretch("stretch (menu: listed screen)");
    if (bounds.min_x <= -ScreenEdge() && bounds.max_x >= ScreenEdge())
      m_covers.push_back({bounds, Pin(0.0f), true});
    return listed(Pin(0.0f), "centre (listed screen)");
  }
  // Only looked for where menus are stretched: elsewhere a full-screen layer outside gameplay
  // keeps its shape anyway (see full_screen below). A listed screen changes every frame too, as a
  // picture of the game's own rendering (Godzilla's character select), and is not a movie.
  if (!texture_names.empty() && c.bWidescreenHUDStretchMenus && !IsGameplay() &&
      IsMovie(bounds, texture_names))
  {
    // Stretched like the menu it plays in (also while the menu settles after gameplay, when other
    // full-screen layers still keep their shape), with its subtitles stretched along with it.
    if (c.bWidescreenHUDStretchMovies)
      return stretch("stretch (movie)");
    m_picture_drawn = true;
    if (bounds.min_x <= -ScreenEdge() && bounds.max_x >= ScreenEdge())
      m_covers.push_back({bounds, Pin(0.0f), true});
    return listed(Pin(0.0f), "keep shape (movie)");
  }
  if (StretchesMenu())
    return stretch("stretch (menu)");

  // A full-screen layer. Outside gameplay it is a picture (a title, a menu's art, a movie) or a
  // fill or dim drawn over one, often in strips around a box, and keeps its 4:3 shape with it.
  // Over gameplay (fades, flashes, overlays, a backdrop) it fills the width, also in a game that
  // keeps the rest of its 2D in place with a catch-all texture list. An untextured one that writes
  // depth over the whole screen is a clear drawn as a quad: kept to 4:3 it would leave last frame's
  // depth beside it, and the widened scene behind a menu would fail against it there. (A band of a
  // menu is untextured and may write depth too, but does not cover the full height.)
  const bool clear_quad = texture_names.empty() && bpmem.zmode.update_enable &&
                          bounds.min_y <= -ScreenEdge() && bounds.max_y >= ScreenEdge();
  const auto full_screen = [&](std::string_view why) {
    if (!IsGameplay() && !clear_quad)
    {
      m_covers.push_back({bounds, Pin(0.0f), false});
      return Logged(Pin(0.0f), bounds, texture_names, "keep shape (full-screen layer)");
    }
    return stretch(why);
  };

  if (bounds.min_x <= -ScreenEdge() && bounds.max_x >= ScreenEdge())
    return full_screen("stretch (full width)");

  if (!texture_names.empty())
  {
    if (Matches(texture_names, c.widescreen_hud_in_place))
      return listed(Pin(centre), "in place (listed)");
    if (Matches(texture_names, c.widescreen_hud_left))
      return listed(Pin(-1.0f), "left (listed)");
    if (Matches(texture_names, c.widescreen_hud_right))
      return listed(Pin(1.0f), "right (listed)");
    if (Matches(texture_names, c.widescreen_hud_center))
      return listed(Pin(0.0f), "centre (listed)");
  }

  const auto same_place = [&bounds](const Bounds& layer) {
    return std::fabs(layer.min_x - bounds.min_x) < LAYER_MATCH &&
           std::fabs(layer.max_x - bounds.max_x) < LAYER_MATCH &&
           std::fabs(layer.min_y - bounds.min_y) < LAYER_MATCH &&
           std::fabs(layer.max_y - bounds.max_y) < LAYER_MATCH;
  };
  if (std::ranges::any_of(m_layers, same_place))
  {
    if (m_layers_seen.size() < MAX_PLACED)
      m_layers_seen.push_back(bounds);
    return full_screen("stretch (tile of a full-screen layer)");
  }

  // Text drawn a letter at a time is placed by its whole block (last frame's, see m_text_blocks):
  // by its own centre, the letters of a centred line reaching into the outer thirds went to the
  // edges, apart from the rest ("CONT | ROLLER SOCKET 1 P | AUSED", NBA 2K3).
  float side_x = centre;
  bool by_block = false;
  Bounds text_block;
  if (texture_names.size() == 1 && IsTextLike(bounds))
  {
    const std::string font = FontKind(texture_names[0]);
    if (Overlaps(bounds, ScissorInViewport()))
      NoteText(bounds, font);
    for (const TextBlock& tb : m_text_blocks)
    {
      const Bounds& block = tb.bounds;
      if (tb.pieces >= 2 && tb.texture == font &&
          bounds.min_x >= block.min_x - TEXT_MATCH && bounds.max_x <= block.max_x + TEXT_MATCH &&
          bounds.min_y >= block.min_y - TEXT_MATCH && bounds.max_y <= block.max_y + TEXT_MATCH)
      {
        side_x = (block.min_x + block.max_x) * 0.5f;
        by_block = true;
        text_block = block;
        break;
      }
    }
  }

  // Where the element would go on its own.
  Adjustment own = Pin(0.0f);
  std::string_view own_why = by_block ? "centre (text block)" : "centre";
  if (!IsGameplay())
  {
    own_why = "centre (not gameplay)";
  }
  else if (c.bWidescreenHUDKeepLayout)
  {
    own_why = "centre (layout kept)";
  }
  else if (Matches(texture_names, c.widescreen_hud_world))
  {
    if (c.bWidescreenHUDWorldInPlace)
    {
      // Put by the game at a spot of its widened view (a code that widens the camera at its
      // source, so the game's own projection of a unit's marker follows it): drawn as the game
      // drew it, stretched with the picture, and never grouped. Narrowed to its 4:3 shape it
      // went with whatever it overlapped (the cursor, another unit's marker, a flame), so it
      // jumped as those came and went (Army Men: RTS name/health markers, effects).
      return Logged({}, bounds, texture_names, "as drawn (world)");
    }
    else
    {
      // Put by the game at a spot of its 4:3 view of the scene, which the widened scene drew
      // nearer the centre.
      own_why = "centre (world)";
    }
  }
  else if (side_x < -1.0f / 3.0f)
  {
    own = Pin(-1.0f);
    own_why = by_block ? "left (text block)" : "left";
  }
  else if (side_x > 1.0f / 3.0f)
  {
    own = Pin(1.0f);
    own_why = by_block ? "right (text block)" : "right";
  }

  // A piece wholly outside the scissor rectangle is never seen: a line of a scrolling text box that
  // has scrolled out of the box (FireBlade's mission text). It goes where it would by itself and is
  // not recorded, so the visible letters drawn beside it (the next line) are not pulled after it,
  // away from their box. Moved or not, it stays outside: the scissor moves with the draw.
  if (!Overlaps(bounds, ScissorInViewport()))
    return Logged(own, bounds, texture_names, "unseen (outside the scissor)");

  // Pieces of one element (a box and its text, a counter and its icon) are drawn separately but
  // must move together. A listed texture (a HUD font) also follows an element it is only beside
  // when that one is pinned elsewhere: a counter at the end of a bar that reaches the middle third.
  // A text block goes one way as a whole: with the element it lies on when that covers at least half
  // of its width (a text box, a menu bar - also its letters hanging past the bar's end: Rayman
  // Arena's big initials), otherwise by itself, ignoring what only some letters overlap (XGIII's
  // "PAUSED" crossed the box of a decoration pinned right: "PAUS | ED").
  const bool text_rule = by_block && IsGameplay() && !c.bWidescreenHUDKeepLayout &&
                         !Matches(texture_names, c.widescreen_hud_world);
  if (text_rule)
  {
    const float block_width = text_block.max_x - text_block.min_x;
    for (auto it = m_placed.rbegin(); it != m_placed.rend(); ++it)
    {
      // Covering at least half its width and overlapping it in height (round markers drawn on
      // the top edge of a health bar, Naruto).
      const Bounds& e = it->bounds;
      const float covered =
          std::min(e.max_x, text_block.max_x) - std::max(e.min_x, text_block.min_x);
      // Something to lie on: not text itself (a box, a bar), or clearly taller than the text (a
      // health bar under round markers). Text of the same size - a shadow copy of the line drawn
      // as one piece - does not carry it.
      // Heights are the letter's own (its row), not the block's: a leaderboard's rank column is one
      // block of nine rows, each carried by its own row panel (Swingerz Golf).
      const float letter_height = bounds.max_y - bounds.min_y;
      const bool carrier = !IsTextLike(e) || (e.max_y - e.min_y) > 1.3f * letter_height;
      // In height it must hold a good part of the letter, not touch it with an edge (NFL Blitz
      // 2002: a play panel below the centred title reached a third of its height).
      const float shared_height = std::min(e.max_y, bounds.max_y) - std::max(e.min_y, bounds.min_y);
      if (carrier && covered >= 0.5f * block_width && shared_height >= 0.4f * letter_height)
      {
        const Adjustment shared = ReachingEdge(it->adjustment, bounds);
        return place(shared, "with group (text block on it)", it->group, false, false);
      }
    }
  }

  bool overlapping = false;
  const bool joins = !texture_names.empty() && Matches(texture_names, c.widescreen_hud_join);
  if (const Placed* group = FindGroup(bounds, joins ? nullptr : &own, &overlapping, text_rule))
  {
    const Adjustment shared =
        IsGameplay() ? ReachingEdge(group->adjustment, bounds) : group->adjustment;
    return place(shared, shared == group->adjustment ? "with group" : "with group (to the edge)",
                 group->group, false, !overlapping);
  }
  return place(own, own_why);
}

void Frame::NoteText(const Bounds& bounds, const std::string& texture)
{
  // Grow the block it continues; growing may make that block reach others, which fold in.
  auto& blocks = m_text_blocks_seen;
  size_t index = blocks.size();
  for (size_t i = 0; i < blocks.size(); ++i)
  {
    if (blocks[i].texture == texture && ContinuesText(blocks[i].bounds, bounds))
    {
      index = i;
      break;
    }
  }
  if (index == blocks.size())
  {
    if (blocks.size() < MAX_TEXT_BLOCKS)
      blocks.push_back({bounds, texture, 1});
    return;
  }
  blocks[index].bounds.Add(bounds);
  ++blocks[index].pieces;
  for (bool merged = true; merged;)
  {
    merged = false;
    for (size_t i = 0; i < blocks.size(); ++i)
    {
      if (i != index && blocks[i].texture == texture &&
          ContinuesText(blocks[index].bounds, blocks[i].bounds))
      {
        blocks[index].bounds.Add(blocks[i].bounds);
        blocks[index].pieces += blocks[i].pieces;
        blocks.erase(blocks.begin() + i);
        if (i < index)
          --index;
        merged = true;
        break;
      }
    }
  }
}

void Frame::CoverSideBars()
{
  if (m_covers.empty())
    return;
  const std::vector<Cover> covers = std::move(m_covers);
  m_covers.clear();

  // Only an opaque layer hid what was under it; a dim or a fade let it show through. A listed
  // overlay is known to be opaque whatever its blending.
  const BlendMode& blend = bpmem.blendmode;
  const bool opaque =
      !blend.blend_enable && !blend.subtract && !blend.UseLogicOp() && blend.color_update;

  // Normalized device coordinates -> EFB pixels through the layer's viewport.
  const float centre_x = xfmem.viewport.xOrig - VIEWPORT_ORIGIN_OFFSET;
  const float centre_y = xfmem.viewport.yOrig - VIEWPORT_ORIGIN_OFFSET;
  const auto efb_x = [&](float x) { return centre_x + x * xfmem.viewport.wd; };
  const auto efb_y = [&](float y) { return centre_y + y * xfmem.viewport.ht; };
  const auto clear = [](float left, float top, float right, float bottom) {
    // Rounded outwards: a layer drawn in parts with a hairline gap between them (the game's own
    // seam) must not leave a line of what is behind in the strips.
    const MathUtil::Rectangle<int> rect(
        std::max(static_cast<int>(std::floor(left)), 0),
        std::max(static_cast<int>(std::floor(top)), 0),
        std::min(static_cast<int>(std::ceil(right)), static_cast<int>(EFB_WIDTH)),
        std::min(static_cast<int>(std::ceil(bottom)), static_cast<int>(::EFB_HEIGHT)));
    if (rect.left < rect.right && rect.top < rect.bottom)
    {
      BPFunctions::ClearScreen(g_framebuffer_manager.get(), rect, true, true, false,
                               bpmem.zcontrol.pixel_format, 0xFF00, 0, 0);
    }
  };
  for (const Cover& cover : covers)
  {
    if (!opaque && !cover.listed)
      continue;
    const float top = std::min(efb_y(cover.bounds.min_y), efb_y(cover.bounds.max_y));
    const float bottom = std::max(efb_y(cover.bounds.min_y), efb_y(cover.bounds.max_y));
    const auto moved = [&cover](float x) {
      return cover.adjustment.scale * x + cover.adjustment.offset;
    };
    // What the layer covered at full width beside the 4:3 picture, which nothing covers now. Only
    // that: a layer drawn as tiles (a movie in strips) narrows tile by tile, and the part a tile
    // left inside the picture is where its neighbour now is. A layer reaching past the screen's
    // edge was cut off there; narrowed, that part would show beside the picture, so it is cleared
    // up to the picture's edge.
    const float picture_left = moved(-1.0f);
    const float picture_right = moved(1.0f);
    if (cover.bounds.min_x < picture_left)
    {
      clear(efb_x(cover.bounds.min_x), top, efb_x(std::min(cover.bounds.max_x, picture_left)),
            bottom);
    }
    if (cover.bounds.max_x > picture_right)
    {
      clear(efb_x(std::max(cover.bounds.min_x, picture_right)), top, efb_x(cover.bounds.max_x),
            bottom);
    }
  }
}

void Frame::ClearMenuSideBars()
{
  // Whatever ended up beside a menu kept at 4:3 (widened 3D drawn over its picture) was not on the
  // original screen.
  if (!g_ActiveConfig.bWidescreenHUDMenuSideBars || !IsActive() || IsGameplay() || StretchesMenu())
    return;
  const float width = ScreenWidth();
  const int left = static_cast<int>(std::floor(width * (1.0f - NARROW) / 2.0f));
  const int right = static_cast<int>(std::ceil(width * (1.0f + NARROW) / 2.0f));
  const int bottom = static_cast<int>(::EFB_HEIGHT);
  for (const MathUtil::Rectangle<int>& rect :
       {MathUtil::Rectangle<int>(0, 0, left, bottom),
        MathUtil::Rectangle<int>(right, 0, static_cast<int>(width), bottom)})
  {
    BPFunctions::ClearScreen(g_framebuffer_manager.get(), rect, true, true, false,
                             bpmem.zcontrol.pixel_format, 0xFF00, 0, 0);
  }
}
}  // namespace WidescreenHUD
