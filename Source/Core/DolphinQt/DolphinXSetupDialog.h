// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDialog>

class QCheckBox;
class QWidget;

class DolphinXSetupDialog final : public QDialog
{
  Q_OBJECT
public:
  explicit DolphinXSetupDialog(QWidget* parent);

private:
  void Apply();
  QCheckBox* m_widescreen;
  QCheckBox* m_compatibility;
  QCheckBox* m_vsync;
};

namespace DolphinX
{
// Batch launches never invoke this. A rejected dialog is offered again next GUI launch.
void ShowSetup(QWidget* parent, bool force = false);
}  // namespace DolphinX
