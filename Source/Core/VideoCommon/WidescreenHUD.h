// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"

struct PortableVertexDeclaration;

namespace OpcodeDecoder
{
enum class Primitive : u8;
}

// Widescreen HUD anchoring.
//
// A game made widescreen by a camera code still lays out its 2D (HUD, menus, prompts) for a 4:3
// screen, so on a 16:9 display every 2D element comes out stretched. When enabled for a game,
// each orthographic draw is measured on the CPU, split into its separate pieces (one draw often
// holds several elements: all the text of a frame, both players' bars), and each piece is
// narrowed back to its 4:3 shape, pinned to the screen edge or centre it was laid out against:
//   - reaching both sides of the screen (fades, backgrounds, letterbox bars): left full width;
//     so are the tiles of a background drawn in pieces that together reached both sides (known
//     from the previous frame). Outside gameplay one instead keeps its 4:3 shape (a title or menu
//     picture, a movie, a dim drawn in strips around a box), so nothing is stretched; an opaque
//     one still hides what was drawn before it, so the side bars beside it are cleared
//   - overlapping an element already placed this frame (text in its box), or beside one pinned
//     the same way (an icon beside its counter): pinned with it, so pieces never drift apart
//   - outside gameplay (fewer than 16 3D scene draws in this frame and the last, or a full-screen
//     overlay listed for the game, this frame or the last: menus, titles, pause screens, 3D items
//     on a 2D background): pinned to the centre, so the screen keeps its 4:3 composition and 2D
//     stays lined up with 3D parts
//   - over gameplay (a HUD), centre in the left third: pinned to the left edge
//   - over gameplay, centre in the right third: pinned to the right edge
//   - otherwise: pinned to the centre
// Copies of the rendered frame drawn back in 2D (pause screens, transitions) already hold the
// widescreen picture and stay full width. Per-game lists of texture names override all of this
// (see GFX_WIDESCREEN_HUD_* settings), e.g. markers drawn over 3D objects narrow "in place".
namespace WidescreenHUD
{
// Extent, in normalized device coordinates, of some drawn vertices.
struct Bounds
{
  float min_x = 1e30f;
  float max_x = -1e30f;
  float min_y = 1e30f;
  float max_y = -1e30f;

  bool IsValid() const { return min_x <= max_x; }
  void Reset() { *this = {}; }
  void Add(const Bounds& other)
  {
    min_x = std::min(min_x, other.min_x);
    max_x = std::max(max_x, other.max_x);
    min_y = std::min(min_y, other.min_y);
    max_y = std::max(max_y, other.max_y);
  }
};

// x_ndc' = scale * x_ndc + offset, applied to an orthographic projection, or with `viewport` to
// the viewport and scissor of a draw into a window of the screen.
struct Adjustment
{
  float scale = 1.0f;
  float offset = 0.0f;
  bool viewport = false;

  bool IsIdentity() const { return scale == 1.0f && offset == 0.0f; }
  bool operator==(const Adjustment&) const = default;
};

// True when the current game has HUD anchoring on and is being shown widescreen.
bool IsActive();

// Whether a batch's texture names are needed to choose its adjustment.
bool NeedsTextureNames();

// Whether a frame the CPU drew straight into the video frame (a movie), which has no 2D draws to
// keep at their 4:3 shape, is shown whole at its 4:3 shape (GFX_WIDESCREEN_HUD_MEMORY_FRAMES).
bool KeepsMemoryFrames();

// The zoom for the current draw from the game's own letterbox bars (GFX_WIDESCREEN_HUD_LETTERBOX_ZOOM):
// 1 / the band's half-height for a perspective draw on the full-screen viewport while the previous
// frame drew both bars, otherwise 1.
float LetterboxZoom();

// Whether the current draw is measured and anchored like 2D: orthographic, or a perspective
// projection still shaped for the 4:3 screen (3D menu panels and HUD parts, which the game's
// widescreen code does not widen).
bool IsMeasured();
// WHUD-DIAG (TEST ONLY): measure widened 3D too while a frame is dumped, so the dump shows where
// each scene draw lands on screen (finding games that cull to their 4:3 view).
void SetDumpMeasure(bool on);

// The measured vertices of the batch being built, split into pieces: clusters of primitives
// apart from one another.
class Batch
{
public:
  // Adds freshly loaded native vertices. They must stay in place until the batch is drawn.
  void Add(const PortableVertexDeclaration& decl, OpcodeDecoder::Primitive primitive, u8* vertices,
           u32 count);
  void Reset();
  bool IsEmpty() const { return m_pieces.empty(); }
  Bounds Extent() const;
  size_t PieceCount() const { return m_pieces.size(); }
  // Whether every vertex sits at one view depth: a layer laid flat on the screen
  // (WidescreenHUDFlatLayers).
  bool IsFlatLayer() const;
  // WHUD-DIAG (TEST ONLY): every vertex's screen position in native pixels (x 0..640, y 0..480 down),
  // in drawing order, for finding seams between a box's quads.
  std::string DumpVertices() const;

private:
  friend class Frame;

  struct Segment
  {
    u8* vertices;
    u32 count;
  };
  struct Piece
  {
    Bounds bounds;
    std::vector<Segment> segments;
  };

  void AddPiece(const Bounds& bounds, const Segment& segment);
  void Absorb(size_t into, size_t from);
  // Moves a piece's vertices so it lands where `adjustment` would put it. With `split`, only the
  // vertices beyond it (towards `towards_right`'s side) move: one end of a box goes, the other stays.
  void Shift(const Piece& piece, const Adjustment& adjustment) const;
  void Shift(const Piece& piece, const Adjustment& adjustment, float split,
             bool towards_right) const;

  u32 m_stride = 0;
  u32 m_position_offset = 0;
  u32 m_position_components = 0;
  bool m_has_posmtx = false;
  u32 m_posmtx_offset = 0;
  u32 m_shared_matrix = 0;
  std::vector<Piece> m_pieces;
};

// Whether the batch about to be drawn belongs to an on-screen 3D scene: a perspective draw over
// the whole screen that writes depth. (3D-looking menu panels and cards usually don't.)
bool IsSceneDraw();

// Records an EFB region (in EFB pixels) copied to a texture.
void NoteEFBCopy(int left, int top, int right, int bottom);

// Records the width (in EFB pixels) of a frame copied out to the video output: the picture's width
// for a game set to follow it (WidescreenHUDScreenWidth = 0).
void NoteXFBCopy(int width);

// The adjustment for the current draw's viewport and scissor, applied when they are set.
Adjustment GetViewportAdjustment();
void SetViewportAdjustment(const Adjustment& adjustment);

// The adjustment for the current draw's scissor, applied when it is set. A draw moved through its
// projection keeps being clipped where the game meant (a list scrolling inside a box, a device's
// screen) only if its scissor moves with it.
Adjustment GetScissorAdjustment();
void SetScissorAdjustment(const Adjustment& adjustment);

// Applies an adjustment to an x coordinate in EFB pixels.
float AdjustEFBX(const Adjustment& adjustment, float x);

// What has been drawn so far in the current frame, and the choices made for it.
class Frame
{
public:
  void OnSceneDraw() { ++m_scene_draws; }
  void Reset();

  // Places a batch about to be drawn. Returns the adjustment for its projection (or, for a window,
  // its viewport); pieces that must go to different places have their vertices moved instead.
  Adjustment Decide(Batch& batch, std::span<const std::string> texture_names);

  // Call once the batch placed by Decide has been drawn. An opaque full-screen layer that kept its
  // 4:3 shape hid everything drawn before it across the whole width in the original, so the side
  // strips it no longer covers are cleared to black (a little render the game makes in a corner of
  // the screen before covering it with a title picture would otherwise show in the side bar).
  void CoverSideBars();

  // Call before a frame is copied out to the video output. A game that sets WidescreenHUDMenuSideBars
  // shows frames that are not gameplay at 4:3 with black side bars, as in the original.
  void ClearMenuSideBars();

private:
  struct Placed
  {
    Bounds bounds;
    Adjustment adjustment;
    size_t group;
    // Started its group or joined it edge to edge, like the tiles of a picture (rather than on
    // top of another member, like text on a box).
    bool tile;
  };
  struct Group
  {
    // Extent of the group's tiles.
    Bounds tiles;
    // Placed by a per-game texture list rather than automatically.
    bool listed;
  };

  // The placed element a new one belongs with, if any. `own` is where the new one would go by
  // itself (null for a window, which only ever follows a group).
  // `overlapping` (optional) tells whether it was chosen for lying on top of the element.
  // `beside_only`: a letter of a text block, which only joins an element placed like it.
  const Placed* FindGroup(const Bounds& bounds, const Adjustment* own,
                          bool* overlapping = nullptr, bool beside_only = false) const;
  Adjustment DecideWindow(std::span<const std::string> texture_names);
  Adjustment DecidePiece(const Bounds& bounds, std::span<const std::string> texture_names);

  // 3D scene draws so far this frame (see IsSceneDraw).
  size_t m_scene_draws = 0;
  // 3D scene draws in the previous frame.
  size_t m_prev_scene_draws = 0;
  // Whether this frame shows gameplay, whose HUD is pinned to the screen edges.
  bool IsGameplay() const;
  // A listed full-screen overlay was drawn this frame / the previous one. The previous frame
  // counts too because an overlay's contents may be drawn before the overlay itself.
  bool m_screen_drawn = false;
  bool m_screen_drawn_last = false;
  // Frames in a row (frame copies) without enough scene draws for gameplay: a menu stretches only
  // once it has lasted a while (see StretchesMenu). Starts settled, for menus shown at boot.
  size_t m_frames_without_gameplay = std::numeric_limits<size_t>::max() / 2;
  // A listed 4:3 picture (a title, a loading picture) was drawn this frame / the previous one.
  bool m_picture_drawn = false;
  bool m_picture_drawn_last = false;
  // The game's letterbox bars seen this frame (WidescreenHUDLetterboxZoom): the inner edge of the top
  // and the bottom bar as a distance from the centre (0 = not seen).
  float m_letterbox_top = 0.0f;
  float m_letterbox_bottom = 0.0f;
  // Whether a large textured piece outside gameplay is a movie the game decodes into a texture:
  // the same kind of texture with a different picture in it frame after frame (see IsMovie).
  bool IsMovie(const Bounds& bounds, std::span<const std::string> texture_names);
  // Textures of large pieces drawn this frame and in the last few frames, as {kind, name}: the
  // kind is the name without its hashes (its size and format).
  using Seen = std::vector<std::pair<std::string, std::string>>;
  Seen m_large_textures;
  std::vector<Seen> m_large_history;
  // The latest textures taken for movie pictures.
  std::vector<std::string> m_movie_pictures;
  // Whether this frame is a menu shown stretched over the wide screen (see
  // GFX_WIDESCREEN_HUD_STRETCH_MENUS).
  bool StretchesMenu() const;
  std::vector<Placed> m_placed;
  std::vector<Group> m_groups;
  // Pieces of the batch being drawn that are full-screen layers kept at their 4:3 shape, with
  // where they would have been and their adjustment (see CoverSideBars).
  struct Cover
  {
    Bounds bounds;
    Adjustment adjustment;
    // A full-screen overlay listed for the game, known to cover what is under it even when drawn
    // with blending (a picture with a solid alpha channel).
    bool listed;
  };
  std::vector<Cover> m_covers;
  // Pieces of last frame's groups that together reached both screen edges: a background drawn as
  // tiles. Drawn again in the same place, they stay full width.
  std::vector<Bounds> m_layers;
  // The layer tiles seen again this frame, kept for the next one.
  std::vector<Bounds> m_layers_seen;
  // Blocks of text (letters on one line close together, lines stacked into a paragraph) seen last
  // frame: a letter drawn on its own is placed by where its whole block is, so a line crossing a
  // third of the screen is not torn into left, centre and right parts (see DecidePiece).
  // A block is drawn with one texture (the font), so icons beside text or in a column do not
  // count, and has at least two pieces.
  struct TextBlock
  {
    Bounds bounds;
    std::string texture;
    size_t pieces = 0;
  };
  std::vector<TextBlock> m_text_blocks;
  // The blocks built from this frame's letters, kept for the next one.
  std::vector<TextBlock> m_text_blocks_seen;
  void NoteText(const Bounds& bounds, const std::string& texture);
};
}  // namespace WidescreenHUD
