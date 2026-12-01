// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <memory>
#include <vector>

#include <QDialog>
#include <QString>

#include "InputCommon/ControllerInterface/CoreDevice.h"

class QKeyEvent;
class QLabel;
class QTimer;

// "Press a button on the controller for Port N": locks whichever controller pressed it to that
// GameCube port (see InputCommon/PortLock.h).
class PortLockDialog final : public QDialog
{
  Q_OBJECT
public:
  PortLockDialog(QWidget* parent, int port);
  ~PortLockDialog() override;

  // Locks the controller to the port, asking first when it's another port's controller, then
  // offers to copy a mapping if the port has none for this kind of controller.
  // Returns whether the controller is now the port's.
  static bool AssignDevice(QWidget* parent, int port, const ciface::Core::Device& device);
  static void UnlockPort(int port);

  // Points every GameCube config of the port at its locked controller and saves them.
  static void ApplyToPort(int port);
  // The locked controller's name for display, or an empty string when the port isn't locked.
  static QString GetLockedName(int port);
  static bool IsLockedControllerConnected(int port);

  // Connected controllers under their everyday names. Controllers sharing a name are numbered
  // ("Pro Controller 1", "Pro Controller 2") in hardware order, which doesn't change between
  // sessions.
  struct ConnectedController
  {
    QString name;
    std::shared_ptr<ciface::Core::Device> device;
  };
  static std::vector<ConnectedController> GetConnectedControllers();
  static QString GetDisplayName(const ciface::Core::Device& device);
  // The port's controller under its everyday name, "<name> (not connected)" when it's off, or
  // an empty string when the port has none assigned.
  static QString GetAssignedName(int port);

private:
  void keyPressEvent(QKeyEvent* event) override;

  void StartDetection();
  void Poll();
  void Assign(const std::shared_ptr<ciface::Core::Device>& device);
  void Unlock();
  static void OfferMappingCopy(QWidget* parent, int port, const ciface::Core::Device& device);

  const int m_port;
  QLabel* m_countdown_label;
  QTimer* m_poll_timer;
  std::unique_ptr<ciface::Core::InputDetector> m_detector;
  std::chrono::steady_clock::time_point m_deadline;
};
