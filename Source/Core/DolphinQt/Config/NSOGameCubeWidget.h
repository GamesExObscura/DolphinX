// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QWidget>
#include <functional>
#include "InputCommon/ControllerInterface/NSOGameCube/NSOGameCube.h"
class QCheckBox;
class QLabel;
namespace ciface::Core { class Device; }
class NSOGameCubeWidget final : public QWidget
{
  Q_OBJECT
public:
  using StatusProvider = std::function<ciface::NSOGameCube::Status()>;
  using ToggleHandler = std::function<void(bool)>;
  explicit NSOGameCubeWidget(QWidget* parent = nullptr, StatusProvider provider = {}, ToggleHandler toggle = {});
private:
  void Refresh();
  QCheckBox* m_enabled;
  QLabel* m_status;
  StatusProvider m_snapshot;
  ToggleHandler m_toggle;
  QString m_save_error;
};
bool ApplyNSOGameCubeMapping(QWidget* parent, int port, const ciface::Core::Device& device);
