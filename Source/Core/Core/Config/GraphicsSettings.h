// Copyright 2017 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include "Common/Config/Config.h"

enum class AspectMode : int;
enum class ShaderCompilationMode : int;
enum class StereoMode : int;
enum class StereoPerEyeResolution : int;
enum class TextureFilteringMode : int;
enum class AnisotropicFilteringMode : int;
enum class OutputResamplingMode : int;
enum class ColorCorrectionRegion : int;
enum class TriState : int;
enum class FrameDumpResolutionType : int;
enum class VertexLoaderType : int;

namespace Config
{
// Configuration Information

// Graphics.Hardware

extern const Info<bool> GFX_VSYNC;
extern const Info<int> GFX_ADAPTER;

// Graphics.Settings

extern const Info<bool> GFX_WIDESCREEN_HACK;
// Widescreen HUD anchoring (per game, from GameSettings [Video_Settings]): 2D draws keep their
// 4:3 shape and stay pinned to the screen edge or centre they were laid out against.
extern const Info<bool> GFX_WIDESCREEN_HUD;
// Comma-separated texture names (or name prefixes) that override the automatic choice.
extern const Info<std::string> GFX_WIDESCREEN_HUD_STRETCH;
extern const Info<std::string> GFX_WIDESCREEN_HUD_IN_PLACE;
extern const Info<std::string> GFX_WIDESCREEN_HUD_LEFT;
extern const Info<std::string> GFX_WIDESCREEN_HUD_CENTER;
extern const Info<std::string> GFX_WIDESCREEN_HUD_RIGHT;
// Textures of full-screen 2D overlays drawn over the 3D scene (a device, a pause card): a frame
// showing one is laid out like a menu, all of it pinned to the centre.
extern const Info<std::string> GFX_WIDESCREEN_HUD_SCREEN;
// Textures (a HUD font) whose pieces follow an element they are beside even when it is pinned to
// another place than they would be on their own (a counter at the end of a bar).
extern const Info<std::string> GFX_WIDESCREEN_HUD_JOIN;
// Textures of 3D HUD models drawn with the scene's widened projection (a spinning gadget in a
// HUD lens): moved back to where they belong in the HUD.
extern const Info<std::string> GFX_WIDESCREEN_HUD_MODEL;
// Textures of 2D marking a spot in the 3D scene (a name over a player) that the game placed through
// its own 4:3 view: on their own they follow the widened scene towards the centre, inside a box
// they go with the box.
// 2D drawn inside a region of the screen the game copies to a texture again later in the frame is
// left as drawn: scratch work in a corner of the framebuffer (The Incredibles' glow), not shown.
extern const Info<bool> GFX_WIDESCREEN_HUD_SCRATCH_COPIES;
// Only draws without a depth test match GFX_WIDESCREEN_HUD_MODEL: for a game whose HUD texture is
// also drawn over the scene (Blowout's HUD render copy, projected as a light over the level).
extern const Info<bool> GFX_WIDESCREEN_HUD_MODEL_OVERLAYS;
extern const Info<std::string> GFX_WIDESCREEN_HUD_WORLD;
// Frames that are not gameplay (menus) fill the wide screen as their 4:3 screen stretched to it: 2D
// is drawn as it is and widened 3D at the game's own framing. On unless a game turns it off.
extern const Info<bool> GFX_WIDESCREEN_HUD_STRETCH_MENUS;
// Textures of full-screen 4:3 pictures (a title, a loading picture): a menu frame showing one keeps
// its 4:3 shape. A movie decoded into textures keeps it without being listed.
extern const Info<std::string> GFX_WIDESCREEN_HUD_PICTURE;
// Textures of a box the game ran off one edge of the 4:3 screen, for a game whose widescreen code
// places its 2D at the 4:3 width itself: a draw reaching past 3/4 of the way to one edge is
// stretched from its other end so it runs off the wide screen's edge as far. One reaching past both
// edges is widened about the centre, so it runs off both wide edges as it did off the 4:3 ones.
extern const Info<std::string> GFX_WIDESCREEN_HUD_PAST_EDGE;
// Textures of a flat layer the game lays over its whole 4:3 view in 3D (a pause dim): drawn with the
// widened projection it covers only the middle, so where it covers that view it fills the width.
// Other draws with the texture are left alone.
extern const Info<std::string> GFX_WIDESCREEN_HUD_FULL_VIEW;
// Textures of a backdrop the game sized for its 4:3 view in 3D (a sky quad behind the scene): the
// widened projection shows past its sides, so where it ends near the 4:3 view's edges it is stretched
// over the width.
extern const Info<std::string> GFX_WIDESCREEN_HUD_BACKDROP;
extern const Info<std::string> GFX_WIDESCREEN_HUD_FILL;
extern const Info<bool> GFX_WIDESCREEN_HUD_WORLD_IN_PLACE;
// Frames the game draws with the CPU straight into the video frame (movies, some loading screens)
// are shown at their 4:3 shape. Only for games whose CPU-drawn frames are whole pictures: one that
// draws a loading bar over a GPU picture the HUD fix already narrowed must leave this off.
extern const Info<bool> GFX_WIDESCREEN_HUD_MEMORY_FRAMES;
// Movies fill the wide screen like menus (default on, user 2026-11-20): one the game decodes into
// textures (found by the movie detection outside gameplay) is drawn as is, and one the CPU draws
// straight into the video frame is no longer kept at 4:3 (WidescreenHUDMemoryFrames has no effect).
// Off: both keep their 4:3 shape between side bars.
extern const Info<bool> GFX_WIDESCREEN_HUD_STRETCH_MOVIES;
// Cutscenes the game letterboxes itself with two black bars (untextured 2D quads, full width, from
// the screen's top and bottom edges to the same distance from the centre) fill the wide screen with
// the band between the bars: the bars are hidden and the full-screen 3D is zoomed by 1 / band height
// from the next frame. Its view is then the original's, slightly narrower than 4:3, so a set built
// only for the 4:3 view never shows its ends (Jimmy Neutron Boy Genius, user 2026-11-20).
extern const Info<bool> GFX_WIDESCREEN_HUD_LETTERBOX_ZOOM;
// In a stretched menu, 2D that is not a full-screen layer keeps its 4:3 shape around the centre while
// full-screen layers (a backdrop) still fill the width: for menus built of round art that stretching
// turns into ovals (NHL Hitz Pro's VS screen: team discs, VS, logo coins). Per game, default off.
extern const Info<bool> GFX_WIDESCREEN_HUD_MENU_KEEP_SHAPE;
// 2D drawn in a gameplay frame before its first 3D scene draw is left as drawn: for a game that
// draws a texture in 2D at the start of each frame (a shadow map), copies it and clears the screen.
extern const Info<bool> GFX_WIDESCREEN_HUD_PRE_SCENE;
// A game that draws its whole 2D layer (screen clear, bloom tiles, letterbox bars, HUD, text) with
// the scene's own camera, so a widescreen code squeezes it into the middle of the picture (Shamu's
// Deep Sea Adventures): draws at one view depth inside the 4:3 view that cover its width, are listed
// screen copies or are not depth-tested are un-widened, and pieces are then placed like 2D.
extern const Info<bool> GFX_WIDESCREEN_HUD_FLAT_LAYERS;
extern const Info<bool> GFX_WIDESCREEN_HUD_CENTER_WINDOWS;
// Every perspective projection loaded into the GPU is made 4/3 wider (m00 and m02 x3/4), for a game
// whose projections no code can reach: ones baked into display lists it loads with its data
// (Donkey Konga 2's stage backgrounds). Like a code, it changes what the hardware gets.
extern const Info<bool> GFX_WIDESCREEN_PROJECTION;
// A 2D game whose screen is a view of a larger world: every 2D draw keeps its shape around the
// centre (showing what the game drew past the 4:3 edges), and only layers covering exactly the
// screen (fog, dims, letterbox bars) fill the 16:9 width.
extern const Info<bool> GFX_WIDESCREEN_HUD_2D_WIDE;
// Keeps the HUD of gameplay at its 4:3 layout around the centre instead of pinning it to the screen
// edges, for a HUD whose untextured boxes and text would come apart pinned piece by piece (Lord of
// the Rings: The Third Age's battle menus). Full-screen layers still fill the width in gameplay.
extern const Info<bool> GFX_WIDESCREEN_HUD_KEEP_LAYOUT;
// Shows frames that are not gameplay (menus) at 4:3 with black side bars, as in the original, for a
// game whose menus draw widened 3D over a picture kept at its shape (fog in front of a title picture
// would show beside it).
extern const Info<bool> GFX_WIDESCREEN_HUD_MENU_SIDE_BARS;
// The part of the framebuffer the game draws its picture in (640 x 480 unless the game renders
// smaller and has the video output scale it up, e.g. 512 x 384).
// Projection aspects (y scale over x scale, comma-separated) other than the viewport's and 4:3 that
// a game uses for 3D drawn as part of a 4:3 layout (menus), so it is placed like 2D.
extern const Info<std::string> GFX_WIDESCREEN_HUD_FLAT_ASPECTS;
// 3D scene draws a frame needs to count as gameplay, whose HUD is pinned to the screen edges (0 =
// the default, 16). A game drawing few, large 3D pieces needs fewer; a very high number keeps the
// whole HUD at its 4:3 layout.
extern const Info<int> GFX_WIDESCREEN_HUD_MIN_SCENE_DRAWS;
// How close to both sides (normalized, out of 1.0) a 2D layer must reach to count as full-screen
// (0 = the default, 0.97). Lower for a game whose full-screen layers stop short of an edge.
extern const Info<float> GFX_WIDESCREEN_HUD_SCREEN_EDGE;
// Pieces of one 2D draw on the same line count as one element across a gap up to this wide
// (normalized, 0 = off), for a game that draws an icon in the middle of a line of text.
extern const Info<float> GFX_WIDESCREEN_HUD_LINE_GAP;
// The width of the picture in framebuffer pixels (640). 0 = the width of the last frame copied out
// to the video output, for a game whose picture changes width (a collection showing emulated games
// in a narrower picture than its menus).
extern const Info<int> GFX_WIDESCREEN_HUD_SCREEN_WIDTH;
extern const Info<int> GFX_WIDESCREEN_HUD_SCREEN_HEIGHT;
extern const Info<AspectMode> GFX_ASPECT_RATIO;
extern const Info<int> GFX_CUSTOM_ASPECT_RATIO_WIDTH;
extern const Info<int> GFX_CUSTOM_ASPECT_RATIO_HEIGHT;
extern const Info<AspectMode> GFX_SUGGESTED_ASPECT_RATIO;
extern const Info<u32> GFX_WIDESCREEN_HEURISTIC_TRANSITION_THRESHOLD;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_ASPECT_RATIO_SLOP;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_STANDARD_RATIO;
extern const Info<float> GFX_WIDESCREEN_HEURISTIC_WIDESCREEN_RATIO;
extern const Info<bool> GFX_CROP_TO_ASPECT_RATIO;
extern const Info<bool> GFX_CROP_CUSTOM;
extern const Info<int> GFX_CROP_CUSTOM_LEFT;
extern const Info<int> GFX_CROP_CUSTOM_TOP;
extern const Info<int> GFX_CROP_CUSTOM_RIGHT;
extern const Info<int> GFX_CROP_CUSTOM_BOTTOM;
extern const Info<int> GFX_SAFE_TEXTURE_CACHE_COLOR_SAMPLES;
extern const Info<bool> GFX_SHOW_FPS;
extern const Info<bool> GFX_SHOW_FTIMES;
extern const Info<bool> GFX_SHOW_VPS;
extern const Info<bool> GFX_SHOW_VTIMES;
extern const Info<bool> GFX_SHOW_GRAPHS;
extern const Info<bool> GFX_SHOW_SPEED;
extern const Info<bool> GFX_SHOW_SPEED_COLORS;
extern const Info<bool> GFX_MOVABLE_PERFORMANCE_METRICS;
extern const Info<int> GFX_PERF_SAMP_WINDOW;
extern const Info<bool> GFX_SHOW_NETPLAY_PING;
extern const Info<bool> GFX_SHOW_NETPLAY_MESSAGES;
extern const Info<bool> GFX_LOG_RENDER_TIME_TO_FILE;
extern const Info<bool> GFX_OVERLAY_STATS;
extern const Info<bool> GFX_OVERLAY_PROJ_STATS;
extern const Info<bool> GFX_OVERLAY_SCISSOR_STATS;
extern const Info<bool> GFX_SHOW_INTERNAL_RESOLUTION;
extern const Info<bool> GFX_DUMP_TEXTURES;
extern const Info<bool> GFX_DUMP_MIP_TEXTURES;
extern const Info<bool> GFX_DUMP_BASE_TEXTURES;
extern const Info<int> GFX_TEXTURE_PNG_COMPRESSION_LEVEL;
extern const Info<bool> GFX_HIRES_TEXTURES;
extern const Info<bool> GFX_CACHE_HIRES_TEXTURES;
extern const Info<bool> GFX_DUMP_EFB_TARGET;
extern const Info<bool> GFX_DUMP_XFB_TARGET;
extern const Info<bool> GFX_DUMP_FRAMES_AS_IMAGES;
extern const Info<bool> GFX_USE_LOSSLESS;
extern const Info<std::string> GFX_DUMP_FORMAT;
extern const Info<std::string> GFX_DUMP_CODEC;
extern const Info<std::string> GFX_DUMP_PIXEL_FORMAT;
extern const Info<std::string> GFX_DUMP_ENCODER;
extern const Info<std::string> GFX_DUMP_PATH;
extern const Info<int> GFX_BITRATE_KBPS;
extern const Info<FrameDumpResolutionType> GFX_FRAME_DUMPS_RESOLUTION_TYPE;
extern const Info<int> GFX_PNG_COMPRESSION_LEVEL;
extern const Info<bool> GFX_ENABLE_GPU_TEXTURE_DECODING;
extern const Info<bool> GFX_ENABLE_PIXEL_LIGHTING;
extern const Info<bool> GFX_FAST_DEPTH_CALC;
extern const Info<u32> GFX_MSAA;
extern const Info<bool> GFX_SSAA;
extern const Info<int> GFX_EFB_SCALE;
extern const Info<int> GFX_MAX_EFB_SCALE;
extern const Info<bool> GFX_TEXFMT_OVERLAY_ENABLE;
extern const Info<bool> GFX_TEXFMT_OVERLAY_CENTER;
extern const Info<bool> GFX_ENABLE_WIREFRAME;
extern const Info<bool> GFX_DISABLE_FOG;
extern const Info<bool> GFX_BORDERLESS_FULLSCREEN;
extern const Info<bool> GFX_ENABLE_VALIDATION_LAYER;
extern const Info<bool> GFX_BACKEND_MULTITHREADING;
extern const Info<int> GFX_COMMAND_BUFFER_EXECUTE_INTERVAL;
extern const Info<bool> GFX_SHADER_CACHE;
extern const Info<bool> GFX_WAIT_FOR_SHADERS_BEFORE_STARTING;
extern const Info<ShaderCompilationMode> GFX_SHADER_COMPILATION_MODE;
extern const Info<int> GFX_SHADER_COMPILER_THREADS;
extern const Info<int> GFX_SHADER_PRECOMPILER_THREADS;
extern const Info<bool> GFX_SAVE_TEXTURE_CACHE_TO_STATE;
extern const Info<bool> GFX_PREFER_VS_FOR_LINE_POINT_EXPANSION;
extern const Info<bool> GFX_CPU_CULL;

extern const Info<TriState> GFX_MTL_MANUALLY_UPLOAD_BUFFERS;
extern const Info<TriState> GFX_MTL_USE_PRESENT_DRAWABLE;

extern const Info<bool> GFX_SW_DUMP_OBJECTS;
extern const Info<bool> GFX_SW_DUMP_TEV_STAGES;
extern const Info<bool> GFX_SW_DUMP_TEV_TEX_FETCHES;

extern const Info<bool> GFX_PREFER_GLES;

extern const Info<bool> GFX_MODS_ENABLE;

// Graphics.Enhancements

extern const Info<TextureFilteringMode> GFX_ENHANCE_FORCE_TEXTURE_FILTERING;
// NOTE - this is x in (1 << x)
extern const Info<AnisotropicFilteringMode> GFX_ENHANCE_MAX_ANISOTROPY;
extern const Info<OutputResamplingMode> GFX_ENHANCE_OUTPUT_RESAMPLING;
extern const Info<std::string> GFX_ENHANCE_POST_SHADER;
extern const Info<bool> GFX_ENHANCE_FORCE_TRUE_COLOR;
extern const Info<bool> GFX_ENHANCE_DISABLE_COPY_FILTER;
extern const Info<bool> GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION;
extern const Info<float> GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION_THRESHOLD;
extern const Info<bool> GFX_ENHANCE_HDR_OUTPUT;

// Color.Correction

static constexpr float GFX_CC_GAME_GAMMA_MIN = 2.2f;
static constexpr float GFX_CC_GAME_GAMMA_MAX = 2.8f;

static constexpr float GFX_CC_DISPLAY_GAMMA_MIN = 2.2f;
static constexpr float GFX_CC_DISPLAY_GAMMA_MAX = 2.4f;

static constexpr float GFX_CC_HDR_PAPER_WHITE_NITS_MIN = 80.f;
static constexpr float GFX_CC_HDR_PAPER_WHITE_NITS_MAX = 500.f;

extern const Info<bool> GFX_CC_CORRECT_COLOR_SPACE;
extern const Info<ColorCorrectionRegion> GFX_CC_GAME_COLOR_SPACE;
extern const Info<bool> GFX_CC_CORRECT_GAMMA;
extern const Info<float> GFX_CC_GAME_GAMMA;
extern const Info<bool> GFX_CC_SDR_DISPLAY_GAMMA_SRGB;
extern const Info<float> GFX_CC_SDR_DISPLAY_CUSTOM_GAMMA;
extern const Info<float> GFX_CC_HDR_PAPER_WHITE_NITS;

// Graphics.Stereoscopy

extern const Info<StereoMode> GFX_STEREO_MODE;
extern const Info<bool> GFX_STEREO_PER_EYE_RESOLUTION_FULL;
extern const Info<float> GFX_STEREO_DEPTH;
extern const Info<float> GFX_STEREO_CONVERGENCE_PERCENTAGE;
extern const Info<bool> GFX_STEREO_SWAP_EYES;
extern const Info<float> GFX_STEREO_CONVERGENCE;
extern const Info<bool> GFX_STEREO_EFB_MONO_DEPTH;
extern const Info<float> GFX_STEREO_DEPTH_PERCENTAGE;

// Stereoscopy pseudo-limits for consistent behavior between enhancements tab and hotkeys.
static constexpr float GFX_STEREO_DEPTH_MAXIMUM = 100;
static constexpr float GFX_STEREO_CONVERGENCE_MAXIMUM = 200;

// Graphics.Hacks

extern const Info<bool> GFX_HACK_EFB_ACCESS_ENABLE;
extern const Info<bool> GFX_HACK_EFB_DEFER_INVALIDATION;
extern const Info<int> GFX_HACK_EFB_ACCESS_TILE_SIZE;
extern const Info<bool> GFX_HACK_BBOX_ENABLE;
extern const Info<bool> GFX_HACK_FORCE_PROGRESSIVE;
extern const Info<bool> GFX_HACK_SKIP_EFB_COPY_TO_RAM;
extern const Info<bool> GFX_HACK_SKIP_XFB_COPY_TO_RAM;
extern const Info<bool> GFX_HACK_DISABLE_COPY_TO_VRAM;
extern const Info<bool> GFX_HACK_DEFER_EFB_COPIES;
extern const Info<bool> GFX_HACK_IMMEDIATE_XFB;
extern const Info<bool> GFX_HACK_CAP_IMMEDIATE_XFB;
extern const Info<bool> GFX_HACK_SKIP_DUPLICATE_XFBS;
extern const Info<bool> GFX_HACK_EARLY_XFB_OUTPUT;
extern const Info<bool> GFX_HACK_COPY_EFB_SCALED;
extern const Info<bool> GFX_HACK_EFB_EMULATE_FORMAT_CHANGES;
extern const Info<bool> GFX_HACK_VERTEX_ROUNDING;
extern const Info<bool> GFX_HACK_FLUSH_EVERY_DRAW;
extern const Info<bool> GFX_HACK_VI_SKIP;
extern const Info<u32> GFX_HACK_MISSING_COLOR_VALUE;
extern const Info<bool> GFX_HACK_FAST_TEXTURE_SAMPLING;
#ifdef __APPLE__
extern const Info<bool> GFX_HACK_NO_MIPMAPPING;
#endif

// Graphics.GameSpecific

extern const Info<bool> GFX_PERF_QUERIES_ENABLE;

// Android custom GPU drivers

extern const Info<std::string> GFX_DRIVER_LIB_NAME;

// Vertex loader

extern const Info<VertexLoaderType> GFX_VERTEX_LOADER_TYPE;

}  // namespace Config
