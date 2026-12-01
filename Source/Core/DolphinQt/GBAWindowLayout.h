// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef HAS_LIBMGBA

#include <QString>

class GBAWidget;

// Placement of the GBA (Integrated) windows. Slots follow the GBA number:
// GBA1 top left, GBA2 top right, GBA3 bottom left, GBA4 bottom right.
namespace GBAWindowLayout
{
enum class Mode : int
{
  // Each window reopens where it was last left.
  RememberPosition = 0,
  // The windows split the screen into equal tiles that meet edge to edge: one fills it, two take
  // the left and right halves, three or four take the quarters.
  Grid = 1,
  // The windows sit in the screen's corners at the corner size and stay on top of the game.
  Corners = 2,
};

Mode GetMode();
void SetMode(Mode mode);

// Size of the windows in the Corners layout, as a multiple of the GBA's 240x160 screen.
// At 1x on a 1080p screen they fit in the black bars beside a 4:3 game.
int GetCornerScale();
void SetCornerScale(int scale);

// The screen the Grid and Corners layouts use. Empty means the primary screen.
QString GetScreenName();
void SetScreenName(const QString& name);

void Register(GBAWidget* widget);
void Unregister(GBAWidget* widget);

// Arranges the open GBA windows for the current mode shortly after, so windows created together
// are arranged together.
void ArrangeSoon();
}  // namespace GBAWindowLayout

#endif  // HAS_LIBMGBA
