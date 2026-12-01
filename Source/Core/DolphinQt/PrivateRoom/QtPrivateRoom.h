// SPDX-License-Identifier: MIT
#pragma once

#include "Room.h"

#include <QString>

class QWidget;

namespace WiiDS
{
// Invoked on the emulator UI thread before the room starts. Return an error
// if the local Wii or DS radio is unavailable.
using PrepareRoom = std::function<QString(RoomOptions&)>;
void ShowPrivateRoom(QWidget* parent, bool wii, PrepareRoom prepare);
}
