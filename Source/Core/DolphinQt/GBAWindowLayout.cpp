// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAS_LIBMGBA

#include "DolphinQt/GBAWindowLayout.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include <QApplication>
#include <QGuiApplication>
#include <QMargins>
#include <QRect>
#include <QScreen>
#include <QSettings>
#include <QTimer>

#include "DolphinQt/GBAWidget.h"
#include "DolphinQt/Settings.h"

#ifdef _WIN32
#include <Windows.h>
#include <dwmapi.h>
#endif

namespace GBAWindowLayout
{
namespace
{
const QString MODE_KEY = QStringLiteral("gbawidget/layout");
const QString SCREEN_KEY = QStringLiteral("gbawidget/layoutscreen");
const QString CORNER_SCALE_KEY = QStringLiteral("gbawidget/cornerscale");

// Gives windows created back to back (one per GBA core at boot) time to all appear first.
constexpr int ARRANGE_DELAY_MS = 150;

std::vector<GBAWidget*> s_widgets;
bool s_arrange_pending = false;

QScreen* GetTargetScreen()
{
  const QString name = GetScreenName();
  for (QScreen* screen : QGuiApplication::screens())
  {
    if (screen->name() == name)
      return screen;
  }
  return QGuiApplication::primaryScreen();
}

// The space the window's frame takes around its client area. Placing frames rather than client
// areas is what makes neighbouring windows meet exactly.
QMargins GetFrameMargins(QWidget* widget)
{
#ifdef _WIN32
  // Windows 11 draws a 1px border outside the frame Qt reports, so frames placed edge to edge by
  // Qt's numbers overlap. Use the frame Windows actually draws.
  const HWND hwnd = reinterpret_cast<HWND>(widget->winId());
  RECT visible;
  RECT client;
  POINT client_origin{};
  if (SUCCEEDED(
          DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))) &&
      GetClientRect(hwnd, &client) && ClientToScreen(hwnd, &client_origin))
  {
    // Native pixels to Qt's device independent pixels.
    const qreal ratio = widget->devicePixelRatioF();
    const auto to_qt = [ratio](LONG pixels) { return qRound(pixels / ratio); };
    return {to_qt(client_origin.x - visible.left), to_qt(client_origin.y - visible.top),
            to_qt(visible.right - (client_origin.x + client.right)),
            to_qt(visible.bottom - (client_origin.y + client.bottom))};
  }
#endif

  const QRect frame = widget->frameGeometry();
  const QRect client_rect = widget->geometry();
  return {client_rect.left() - frame.left(), client_rect.top() - frame.top(),
          frame.right() - client_rect.right(), frame.bottom() - client_rect.bottom()};
}

void SetFrameRect(QWidget* widget, const QRect& frame_rect)
{
  widget->setGeometry(frame_rect.marginsRemoved(GetFrameMargins(widget)));
}

// Equal tiles for `count` windows, as mGBA lays out its multiplayer windows.
std::vector<QRect> GetGridTiles(const QRect& area, size_t count)
{
  if (count <= 1)
    return {area};

  const int half_width = area.width() / 2;
  const int half_height = area.height() / 2;
  const int left = area.left();
  const int top = area.top();
  const int middle_x = left + half_width;
  const int middle_y = top + half_height;
  const int right_width = area.width() - half_width;
  const int bottom_height = area.height() - half_height;

  if (count == 2)
    return {QRect(left, top, half_width, area.height()),
            QRect(middle_x, top, right_width, area.height())};

  return {QRect(left, top, half_width, half_height), QRect(middle_x, top, right_width, half_height),
          QRect(left, middle_y, half_width, bottom_height),
          QRect(middle_x, middle_y, right_width, bottom_height)};
}

// Moves the window, keeping its size, into its slot's corner: GBA1 top left, GBA2 top right,
// GBA3 bottom left, GBA4 bottom right.
void MoveToCorner(GBAWidget* widget, const QRect& area)
{
  const int slot = widget->GetPortIndex() % 4;
  const bool right = slot % 2 == 1;
  const bool bottom = slot >= 2;

  const QSize frame_size = widget->geometry().size().grownBy(GetFrameMargins(widget));
  const QPoint position(right ? area.left() + area.width() - frame_size.width() : area.left(),
                        bottom ? area.top() + area.height() - frame_size.height() : area.top());
  SetFrameRect(widget, QRect(position, frame_size));
}

void Arrange()
{
  s_arrange_pending = false;

  std::vector<GBAWidget*> widgets;
  std::ranges::copy_if(s_widgets, std::back_inserter(widgets),
                       [](const GBAWidget* widget) { return widget->isVisible(); });
  std::ranges::sort(widgets, {}, &GBAWidget::GetPortIndex);

  const QRect area = GetTargetScreen()->availableGeometry();

  switch (GetMode())
  {
  case Mode::Grid:
  {
    const std::vector<QRect> tiles = GetGridTiles(area, widgets.size());
    for (size_t i = 0; i < widgets.size() && i < tiles.size(); ++i)
    {
      widgets[i]->showNormal();
      SetFrameRect(widgets[i], tiles[i]);
    }
    break;
  }
  case Mode::Corners:
    for (GBAWidget* widget : widgets)
    {
      widget->SetAlwaysOnTop(true);
      widget->Resize(GetCornerScale());
      MoveToCorner(widget, area);
    }
    break;
  case Mode::RememberPosition:
    // Windows without a saved position start in their corner instead of all on top of each other.
    for (GBAWidget* widget : widgets)
    {
      if (widget->TakeNeedsInitialPlacement())
        MoveToCorner(widget, area);
    }
    break;
  }
}
}  // namespace

Mode GetMode()
{
  const int mode = Settings::GetQSettings().value(MODE_KEY, 0).toInt();
  switch (static_cast<Mode>(mode))
  {
  case Mode::Grid:
  case Mode::Corners:
    return static_cast<Mode>(mode);
  default:
    return Mode::RememberPosition;
  }
}

void SetMode(Mode mode)
{
  const Mode old_mode = GetMode();

  QSettings& settings = Settings::GetQSettings();
  settings.setValue(MODE_KEY, static_cast<int>(mode));
  settings.sync();

  // Corners put the windows on top of the game; leaving it takes them back off.
  if (old_mode == Mode::Corners && mode != Mode::Corners)
  {
    for (GBAWidget* widget : s_widgets)
      widget->SetAlwaysOnTop(false);
  }

  ArrangeSoon();
}

int GetCornerScale()
{
  return std::clamp(Settings::GetQSettings().value(CORNER_SCALE_KEY, 1).toInt(), 1, 4);
}

void SetCornerScale(int scale)
{
  QSettings& settings = Settings::GetQSettings();
  settings.setValue(CORNER_SCALE_KEY, scale);
  settings.sync();
  ArrangeSoon();
}

QString GetScreenName()
{
  return Settings::GetQSettings().value(SCREEN_KEY).toString();
}

void SetScreenName(const QString& name)
{
  QSettings& settings = Settings::GetQSettings();
  settings.setValue(SCREEN_KEY, name);
  settings.sync();
  ArrangeSoon();
}

void Register(GBAWidget* widget)
{
  s_widgets.push_back(widget);
  ArrangeSoon();
}

void Unregister(GBAWidget* widget)
{
  std::erase(s_widgets, widget);
  // The grid tiles depend on how many windows are open.
  if (!s_widgets.empty())
    ArrangeSoon();
}

void ArrangeSoon()
{
  if (s_arrange_pending)
    return;
  s_arrange_pending = true;
  QTimer::singleShot(ARRANGE_DELAY_MS, qApp, &Arrange);
}
}  // namespace GBAWindowLayout

#endif  // HAS_LIBMGBA
