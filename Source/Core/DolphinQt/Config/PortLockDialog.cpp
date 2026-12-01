// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/Config/PortLockDialog.h"
#ifdef _WIN32
#include "DolphinQt/Config/NSOGameCubeWidget.h"
#endif

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <utility>

#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "Common/IniFile.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigManager.h"
#include "Core/HW/GBAPad.h"
#include "Core/HW/GCKeyboard.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/SI/SI_Device.h"
#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "InputCommon/ControlReference/ControlReference.h"
#include "InputCommon/ControllerEmu/Control/Control.h"
#include "InputCommon/ControllerEmu/ControlGroup/ControlGroup.h"
#include "InputCommon/ControllerEmu/ControllerEmu.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/InputConfig.h"
#include "InputCommon/PortLock.h"

namespace
{
constexpr auto DETECTION_TIME = std::chrono::seconds(30);
constexpr auto POLL_INTERVAL = std::chrono::milliseconds(10);

std::array<InputConfig*, 3> GetGameCubeConfigs()
{
  return {Pad::GetConfig(), Pad::GetGBAConfig(), Keyboard::GetConfig()};
}

// The config whose mapping matters for what's plugged into the port right now.
InputConfig* GetActiveConfig(int port)
{
  switch (Config::Get(Config::GetInfoForSIDevice(port)))
  {
  case SerialInterface::SIDEVICE_GC_GBA_EMULATED:
    return Pad::GetGBAConfig();
  case SerialInterface::SIDEVICE_GC_KEYBOARD:
    return Keyboard::GetConfig();
  default:
    return Pad::GetConfig();
  }
}

// Keyboard and mouse devices have mouse buttons; their clicks and movement must not count as
// "this is the controller", or clicking Cancel would assign the mouse.
bool IsMouseInput(const ciface::Core::Device& device, const ciface::Core::Device::Input& input)
{
  if (device.FindInput("Click 0") == nullptr)
    return false;

  const std::string name = input.GetName();
  for (const std::string_view prefix : {"Click", "Cursor", "Axis", "Wheel"})
  {
    if (name.starts_with(prefix))
      return true;
  }
  return false;
}

bool IsKeyboardMouse(const ciface::Core::Device& device)
{
  return device.FindInput("Click 0") != nullptr;
}

bool HasBoundInputs(const ControllerEmu::EmulatedController& controller)
{
  for (const auto& group : controller.groups)
  {
    for (const auto& control : group->controls)
    {
      if (control->control_ref->IsInput() && control->control_ref->BoundCount() > 0)
        return true;
    }
  }
  return false;
}

QString DisplayName(const std::string& device_string)
{
  ciface::Core::DeviceQualifier devq;
  devq.FromString(device_string);
  return QString::fromStdString(devq.name);
}
}  // namespace

PortLockDialog::PortLockDialog(QWidget* parent, int port) : QDialog(parent), m_port(port)
{
  setWindowTitle(tr("Assign Controller to Port %1").arg(port + 1));

  auto* instructions = new QLabel(
      tr("<b>Press any button on the controller that should be Port %1.</b><br><br>"
         "It stays on this port even when other controllers are connected, reconnected or "
         "turned on in a different order.")
          .arg(port + 1));
  instructions->setWordWrap(true);

  const QString assigned = GetAssignedName(port);
  auto* status =
      new QLabel(tr("Currently: %1").arg(assigned.isEmpty() ? tr("Not Assigned") : assigned));

  m_countdown_label = new QLabel();

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto* unlock = buttons->addButton(tr("Unlock Port"), QDialogButtonBox::ResetRole);
  unlock->setEnabled(InputCommon::PortLock::IsLocked(port));
  connect(unlock, &QPushButton::clicked, this, &PortLockDialog::Unlock);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  // Keyboard presses are how a keyboard gets assigned, so they must not reach the buttons.
  for (QPushButton* button : buttons->findChildren<QPushButton*>())
  {
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoDefault(false);
  }

  auto* layout = new QVBoxLayout(this);
  layout->addWidget(instructions);
  layout->addWidget(status);
  layout->addWidget(m_countdown_label);
  layout->addWidget(buttons);
  setMinimumWidth(420);

  m_poll_timer = new QTimer(this);
  m_poll_timer->setInterval(POLL_INTERVAL);
  connect(m_poll_timer, &QTimer::timeout, this, &PortLockDialog::Poll);

  m_deadline = std::chrono::steady_clock::now() + DETECTION_TIME;
  StartDetection();
  m_poll_timer->start();
}

PortLockDialog::~PortLockDialog() = default;

void PortLockDialog::keyPressEvent(QKeyEvent* event)
{
  // Swallow everything, Escape and Return included: keys are input to detect here.
  event->accept();
}

void PortLockDialog::StartDetection()
{
  m_detector = std::make_unique<ciface::Core::InputDetector>();
  const auto device_strings = g_controller_interface.GetAllDeviceStrings();
  m_detector->Start(g_controller_interface, device_strings);
}

void PortLockDialog::Poll()
{
  const auto remaining = m_deadline - std::chrono::steady_clock::now();
  if (remaining <= std::chrono::steady_clock::duration::zero())
  {
    reject();
    return;
  }

  const auto seconds_left = std::chrono::duration_cast<std::chrono::seconds>(remaining).count() + 1;
  m_countdown_label->setText(tr("Waiting for a button press... %1").arg(seconds_left));

  m_detector->Update(DETECTION_TIME, std::chrono::milliseconds(0), DETECTION_TIME);

  for (const auto& detection : m_detector->GetResults())
  {
    if (!IsMouseInput(*detection.device, *detection.input))
    {
      Assign(detection.device);
      return;
    }
  }

  // Only mouse activity was seen and the detector gave up on it. Keep listening.
  if (m_detector->IsComplete())
    StartDetection();
}

void PortLockDialog::Assign(const std::shared_ptr<ciface::Core::Device>& device)
{
  m_poll_timer->stop();

  if (AssignDevice(this, m_port, *device))
    accept();
  else
    reject();
}

bool PortLockDialog::AssignDevice(QWidget* parent, int port, const ciface::Core::Device& device)
{
  const std::optional<int> other_port = InputCommon::PortLock::FindPort(device);
  if (other_port == port)
    return true;

  if (other_port)
  {
    const auto answer =
        ModalMessageBox::question(parent, tr("Controller Already Assigned"),
                                  tr("%1 is Port %2's controller. Move it to Port %3?")
                                      .arg(GetDisplayName(device))
                                      .arg(*other_port + 1)
                                      .arg(port + 1));
    if (answer != QMessageBox::Yes)
      return false;
  }

#ifdef _WIN32
  if (!ApplyNSOGameCubeMapping(parent, port, device))
    return false;
#endif
  InputCommon::PortLock::Lock(port, device);
  SConfig::GetInstance().SaveSettings();

  ApplyToPort(port);
  if (other_port)
    ApplyToPort(*other_port);

  if (!IsKeyboardMouse(device))
    OfferMappingCopy(parent, port, device);

  return true;
}

void PortLockDialog::OfferMappingCopy(QWidget* parent, int port, const ciface::Core::Device& device)
{
  InputConfig* const config = GetActiveConfig(port);
  auto* const target = config->GetController(port);
  if (HasBoundInputs(*target))
    return;

  // Another port already mapped for the same kind of controller can lend its mapping.
  for (int other = 0; other < InputCommon::PortLock::NUM_PORTS; ++other)
  {
    if (other == port || other >= config->GetControllerCount())
      continue;

    auto* const donor = config->GetController(other);
    const auto& donor_device = donor->GetDefaultDevice();
    if (donor_device.source != device.GetSource() || donor_device.name != device.GetName() ||
        !HasBoundInputs(*donor))
    {
      continue;
    }

    const auto answer = ModalMessageBox::question(
        parent, tr("Copy Button Mapping?"),
        tr("Port %1 has no buttons mapped that work with %2.\n\n"
           "Copy the button mapping Port %3 uses for the same kind of controller?")
            .arg(port + 1)
            .arg(GetDisplayName(device))
            .arg(other + 1));
    if (answer != QMessageBox::Yes)
      return;

    Common::IniFile::Section section;
    {
      const auto lock = ControllerEmu::EmulatedController::GetStateLock();
      donor->SaveConfig(&section);
      target->LoadConfig(&section);
    }
    ApplyToPort(port);
    return;
  }
}

void PortLockDialog::Unlock()
{
  UnlockPort(m_port);
  accept();
}

void PortLockDialog::UnlockPort(int port)
{
  if (!InputCommon::PortLock::IsLocked(port))
    return;

  InputCommon::PortLock::Unlock(port);
  SConfig::GetInstance().SaveSettings();

  // A port parked on its missing controller would stay idle; let it match by ID again.
  for (InputConfig* config : GetGameCubeConfigs())
  {
    if (port >= config->GetControllerCount())
      continue;

    auto* const controller = config->GetController(port);
    {
      const auto lock = ControllerEmu::EmulatedController::GetStateLock();
      auto devq = controller->GetDefaultDevice();
      if (devq.cid < 0 && !devq.name.empty())
      {
        devq.cid = 0;
        controller->SetDefaultDevice(devq);
      }
    }
    controller->UpdateReferences(g_controller_interface);
    config->SaveConfig();
  }
}

QString PortLockDialog::GetAssignedName(int port)
{
  if (!InputCommon::PortLock::IsLocked(port))
    return {};

  const auto devq = InputCommon::PortLock::Resolve(port, g_controller_interface);
  if (devq && devq->cid >= 0)
  {
    if (const auto device = g_controller_interface.FindDevice(*devq))
      return GetDisplayName(*device);
  }
  return tr("%1 (not connected)").arg(GetLockedName(port));
}

QString PortLockDialog::GetDisplayName(const ciface::Core::Device& device)
{
  for (const ConnectedController& controller : GetConnectedControllers())
  {
    if (controller.device.get() == &device)
      return controller.name;
  }
  return QString::fromStdString(device.GetName());
}

auto PortLockDialog::GetConnectedControllers() -> std::vector<ConnectedController>
{
  auto devices = g_controller_interface.GetAllDevices();
  std::erase_if(devices, [](const auto& device) { return device->Inputs().empty(); });

  // Same-named controllers are numbered in the order of their hardware identity, so the same
  // physical controller gets the same number every session when all of them are connected.
  std::ranges::sort(devices, [](const auto& a, const auto& b) {
    return std::pair(a->GetName(), InputCommon::PortLock::GetIdentity(*a)) <
           std::pair(b->GetName(), InputCommon::PortLock::GetIdentity(*b));
  });

  std::vector<ConnectedController> result;
  for (size_t i = 0; i < devices.size(); ++i)
  {
    const std::string& name = devices[i]->GetName();
    QString label =
        (name == "Keyboard Mouse") ? tr("Keyboard and Mouse") : QString::fromStdString(name);

    const auto same_name = [&](const auto& device) { return device->GetName() == name; };
    if (std::ranges::count_if(devices, same_name) > 1)
    {
      const auto number =
          std::ranges::count_if(devices.begin(), devices.begin() + i, same_name) + 1;
      label = QStringLiteral("%1 %2").arg(label).arg(number);
    }

    result.push_back({std::move(label), devices[i]});
  }
  return result;
}

void PortLockDialog::ApplyToPort(int port)
{
  for (InputConfig* config : GetGameCubeConfigs())
  {
    if (port >= config->GetControllerCount())
      continue;

    config->ApplyPortLock(port);
    config->GetController(port)->UpdateReferences(g_controller_interface);
    config->SaveConfig();
  }
}

QString PortLockDialog::GetLockedName(int port)
{
  return DisplayName(InputCommon::PortLock::GetLockedDeviceString(port));
}

bool PortLockDialog::IsLockedControllerConnected(int port)
{
  const auto devq = InputCommon::PortLock::Resolve(port, g_controller_interface);
  return devq && devq->cid >= 0;
}
