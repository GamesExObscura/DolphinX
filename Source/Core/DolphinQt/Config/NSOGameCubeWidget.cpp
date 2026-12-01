// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#include "DolphinQt/Config/NSOGameCubeWidget.h"
#include <QCheckBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <exception>
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Core/ConfigManager.h"
#include "Core/Config/MainSettings.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/SI/SI_Device.h"
#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "InputCommon/ControllerEmu/ControllerEmu.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/InputConfig.h"
namespace NSO = ciface::NSOGameCube;
NSOGameCubeWidget::NSOGameCubeWidget(QWidget* parent, StatusProvider provider, ToggleHandler toggle)
    : QWidget(parent), m_snapshot(std::move(provider)), m_toggle(std::move(toggle))
{
  if (!m_snapshot) m_snapshot = NSO::GetStatus;
  if (!m_toggle) m_toggle = NSO::SetEnabled;
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  m_enabled = new QCheckBox(tr("Enable NSO GameCube support"));
  m_enabled->setToolTip(tr("Automatically discovers and reconnects NSO controllers while enabled. "
                          "Turning this off keeps saved controllers and port assignments."));
  layout->addWidget(m_enabled);
  m_status = new QLabel;
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  connect(m_enabled, &QCheckBox::toggled, this, [this](bool enabled) {
    try { m_toggle(enabled); m_save_error.clear(); }
    catch (const std::exception& e) { m_save_error = QString::fromUtf8(e.what()); }
    Refresh();
  });
  auto* timer = new QTimer(this);
  timer->setInterval(200);
  connect(timer, &QTimer::timeout, this, &NSOGameCubeWidget::Refresh);
  timer->start();
  Refresh();
}
void NSOGameCubeWidget::Refresh()
{
  const auto status = m_snapshot();
  const QSignalBlocker blocker(m_enabled);
  m_enabled->setChecked(status.enabled);
  m_enabled->setEnabled(status.available);
  int remembered = 0;
  QStringList connected;
  QStringList errors;
  for (const auto& pad : status.controllers)
  {
    if (!pad.address.empty()) ++remembered;
    if (pad.connected) connected.append(tr("NSO %1").arg(pad.id + 1));
    else if (!pad.address.empty() && !pad.status.empty() &&
             !pad.status.starts_with("Remembered;") && !pad.status.starts_with("Disconnected;") &&
             pad.status != "Connecting") errors.append(tr("NSO %1: %2").arg(pad.id + 1).arg(QString::fromStdString(pad.status)));
  }
  QString text;
  if (!status.available) text = tr("NSO support is not ready.");
  else if (!status.enabled)
    text = tr("NSO support off. %1 remembered controller(s) retained.").arg(remembered) +
           (status.active ? tr(" Disconnecting...") : QString());
  else
  {
    text = tr("NSO support on. %1 connected; %2 remembered.").arg(connected.size()).arg(remembered);
    if (!connected.isEmpty()) text += QStringLiteral(" ") + connected.join(QStringLiteral(", ")) + QStringLiteral(".");
    else if (status.message.empty() && errors.isEmpty())
      text += status.active ? tr(" Listening; press a controller button.") : tr(" Starting...");
    if (remembered == 0) text += tr(" For initial setup, hold SYNC once.");
    if (!status.message.empty()) text += QStringLiteral(" ") + QString::fromStdString(status.message);
    if (!errors.isEmpty()) text += QStringLiteral(" ") + errors.join(QStringLiteral(" "));
  }
  if (!m_save_error.isEmpty()) text = m_save_error + QStringLiteral(" ") + text;
  m_status->setText(text);
}

bool ApplyNSOGameCubeMapping(QWidget* parent, int port, const ciface::Core::Device& device)
{
  if (device.GetSource() != "NSO GameCube")
    return true;
  auto* config = Pad::GetConfig();
  if (port < 0 || port >= config->GetControllerCount())
    return false;
  auto* controller = config->GetController(port);
  Common::IniFile::Section section;
  { const auto lock = ControllerEmu::EmulatedController::GetStateLock(); controller->SaveConfig(&section); }
  // Keep the prior port mapping available as a profile before automatic NSO mapping.
  const std::string backup_dir = File::GetUserPath(D_CONFIG_IDX) + "Profiles/GCPad/";
  const std::string backup_path = backup_dir + "Before NSO Port " + std::to_string(port + 1) + ".ini";
  if (!File::Exists(backup_path))
  {
    Common::IniFile backup;
    *backup.GetOrCreateSection("Profile") = section;
    if (!File::CreateFullPath(backup_dir) || !backup.Save(backup_path))
    {
      ModalMessageBox::warning(parent, QObject::tr("NSO GameCube"), QObject::tr("Could not back up this port's mapping. Its mapping was kept."));
      return false;
    }
  }
  const auto bind = [&](const char* key, const char* input) { section.Set(key, std::string("`") + input + "`"); };
  for (const char* button : {"A", "B", "X", "Y", "Z", "Start"})
    section.Set(std::string("Buttons/") + button, std::string("`") + button + "`");
  for (const char* trigger : {"L", "R", "L-Analog", "R-Analog"})
    section.Set(std::string("Triggers/") + trigger, std::string("`") + trigger + "`");
  bind("Main Stick/Up", "Stick Y+"); bind("Main Stick/Down", "Stick Y-");
  bind("Main Stick/Left", "Stick X-"); bind("Main Stick/Right", "Stick X+");
  bind("C-Stick/Up", "C-Stick Y+"); bind("C-Stick/Down", "C-Stick Y-");
  bind("C-Stick/Left", "C-Stick X-"); bind("C-Stick/Right", "C-Stick X+");
  for (const char* direction : {"Up", "Down", "Left", "Right"})
    section.Set(std::string("D-Pad/") + direction, std::string("`D-Pad ") + direction + "`");
  bind("Rumble/Motor", "Motor");
  section.Set("Main Stick/Modifier", std::string());
  section.Set("C-Stick/Modifier", std::string());
  section.Set("Triggers/Dead Zone", 0.0);
  section.Set("Main Stick/Dead Zone", 0.0);
  section.Set("C-Stick/Dead Zone", 0.0);
  section.Set("Device", device.GetQualifiedName());
  {
    const auto lock = ControllerEmu::EmulatedController::GetStateLock();
    controller->LoadConfig(&section);
  }
  controller->UpdateReferences(g_controller_interface);
  config->SaveConfig();
  Config::SetBaseOrCurrent(Config::GetInfoForSIDevice(port), SerialInterface::SIDEVICE_GC_CONTROLLER);
  return true;
}
