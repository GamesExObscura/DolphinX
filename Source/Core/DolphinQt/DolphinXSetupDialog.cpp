// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/DolphinXSetupDialog.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <QCheckBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStringList>
#include <QVBoxLayout>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "DolphinQt/Settings.h"

namespace
{
constexpr int SETUP_VERSION = 1;
const QString SETUP_KEY = QStringLiteral("DolphinX/SetupVersion");

QString ProfileRoot()
{
  return QDir(QString::fromStdString(File::GetSysDirectory()))
      .filePath(QStringLiteral("DolphinX/Profiles"));
}

bool SafeRelativePath(const QString& path)
{
  return !path.isEmpty() && QDir::isRelativePath(path) && !path.contains(QLatin1Char('\\')) &&
         QDir::cleanPath(path) == path && path != QStringLiteral("..") &&
         !path.startsWith(QStringLiteral("../"));
}

bool ReadAsset(const QJsonObject& asset, QByteArray* contents)
{
  const QString relative = asset.value(QStringLiteral("file")).toString();
  if (!SafeRelativePath(relative))
    return false;
  QFile file(ProfileRoot() + QLatin1Char('/') + relative);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  *contents = file.readAll();
  return file.error() == QFileDevice::NoError &&
         QCryptographicHash::hash(*contents, QCryptographicHash::Sha256).toHex() ==
             asset.value(QStringLiteral("sha256")).toString().toLatin1();
}

struct CodeBlock
{
  std::string name;
  std::vector<std::string> lines;
};

std::vector<CodeBlock> Blocks(const std::vector<std::string>& lines)
{
  std::vector<CodeBlock> blocks;
  for (const auto& line : lines)
  {
    if (!line.empty() && line.front() == '$')
      blocks.push_back({line, {}});
    if (!blocks.empty())
      blocks.back().lines.push_back(line);
  }
  return blocks;
}

std::string Payload(const CodeBlock& block)
{
  std::string payload;
  for (auto line : block.lines)
  {
    if (line.empty() || line.front() == '$' || line.front() == '*' || line.front() == '#' ||
        line.front() == ';')
      continue;
    for (const unsigned char c : line)
    {
      if (!std::isspace(c))
        payload += static_cast<char>(std::toupper(c));
    }
  }
  return payload;
}

struct InstallResult
{
  int changed = 0;
  int custom_entries_kept = 0;
  bool needs_cheats = false;
  QStringList errors;
};

bool CopyRepairAsset(const QJsonObject& asset, const QString& id, const QString& directory,
                     InstallResult* result)
{
  const QString relative = asset.value(QStringLiteral("target")).toString();
  QByteArray bytes;
  if (!SafeRelativePath(relative) || !relative.startsWith(id + QLatin1Char('/')) ||
      !ReadAsset(asset, &bytes))
  {
    result->errors.push_back(QObject::tr("%1: a repair asset is missing or damaged.").arg(id));
    return false;
  }
  const QString output = QDir(directory).filePath(relative);
  if (QFile::exists(output))
  {
    QFile existing(output);
    if (existing.open(QIODevice::ReadOnly) && existing.readAll() == bytes)
      return true;
    ++result->custom_entries_kept;
    return false;
  }
  if (!QDir().mkpath(QFileInfo(output).absolutePath()) ||
      !QFile::copy(QDir(ProfileRoot()).filePath(asset.value(QStringLiteral("file")).toString()),
                   output))
  {
    result->errors.push_back(QObject::tr("%1: a repair asset could not be installed.").arg(id));
    return false;
  }
  return true;
}

void InstallGraphicsMods(const QJsonObject& profile, const QString& id,
                         const QString& backup_directory, InstallResult* result)
{
  const auto mods = profile.value(QStringLiteral("graphics_mods")).toArray();
  if (mods.isEmpty())
    return;
  const QString config_path =
      QDir(QString::fromStdString(File::GetUserPath(D_CONFIG_IDX)))
          .filePath(QStringLiteral("GraphicMods/") + id + QStringLiteral(".json"));
  QJsonObject config;
  if (QFile::exists(config_path))
  {
    QFile file(config_path);
    if (!file.open(QIODevice::ReadOnly))
    {
      result->errors.push_back(QObject::tr("%1: graphics-mod choices could not be read.").arg(id));
      return;
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (file.error() != QFileDevice::NoError || !document.isObject() ||
        !document.object().value(QStringLiteral("mods")).isArray())
    {
      result->errors.push_back(
          QObject::tr("%1: existing graphics-mod choices are invalid.").arg(id));
      return;
    }
    config = document.object();
  }
  auto choices = config.value(QStringLiteral("mods")).toArray();
  bool changed = false;
  for (const auto& item : mods)
  {
    const auto asset = item.toObject();
    if (!CopyRepairAsset(asset, id, QString::fromStdString(File::GetUserPath(D_GRAPHICSMOD_IDX)),
                         result))
      continue;
    const QString relative = asset.value(QStringLiteral("target")).toString();
    const bool registered = std::ranges::any_of(choices, [&relative](const auto& choice) {
      const auto object = choice.toObject();
      return object.value(QStringLiteral("source")).toString() == QStringLiteral("user") &&
             object.value(QStringLiteral("path")).toString() == relative;
    });
    // An existing registration, including an explicit disabled choice, belongs to the user.
    if (registered)
      continue;
    choices.push_back(QJsonObject{{QStringLiteral("source"), QStringLiteral("user")},
                                  {QStringLiteral("path"), relative},
                                  {QStringLiteral("enabled"), true},
                                  {QStringLiteral("weight"), 0}});
    changed = true;
  }
  if (!changed)
    return;
  const QString backup =
      QDir(backup_directory)
          .filePath(QStringLiteral("GraphicMods/") + id + QStringLiteral(".json"));
  if (QFile::exists(config_path) &&
      (!QDir().mkpath(QFileInfo(backup).absolutePath()) || !QFile::copy(config_path, backup)))
  {
    result->errors.push_back(
        QObject::tr("%1: graphics-mod choices could not be backed up.").arg(id));
    return;
  }
  config.insert(QStringLiteral("mods"), choices);
  if (!QDir().mkpath(QFileInfo(config_path).absolutePath()))
  {
    result->errors.push_back(
        QObject::tr("%1: graphics-mod directory could not be created.").arg(id));
    return;
  }
  QSaveFile file(config_path);
  const auto bytes = QJsonDocument(config).toJson();
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    result->errors.push_back(QObject::tr("%1: graphics-mod choices could not be saved.").arg(id));
}

// Swaps the lines of one code for the lines of another and leaves everything around it alone.
void ReplaceBlock(std::vector<std::string>* lines, const CodeBlock& block)
{
  const auto begin = std::ranges::find(*lines, block.name);
  if (begin == lines->end())
    return;
  const auto end = std::find_if(begin + 1, lines->end(), [](const std::string& line) {
    return !line.empty() && line.front() == '$';
  });
  const auto position = lines->erase(begin, end);
  lines->insert(position, block.lines.begin(), block.lines.end());
}

// outdated holds the SHA-256 payload hashes of codes that earlier DolphinX versions installed for
// this game and that the incoming profile corrects.
bool MergeProfile(Common::IniFile* current, const Common::IniFile& incoming,
                  const QJsonArray& outdated, InstallResult* result)
{
  bool changed = false;
  // Compare bodies as well as names: a user's different code with the same label is never replaced.
  std::set<std::string> custom_codes;
  for (const std::string section : {"Gecko", "ActionReplay"})
  {
    std::vector<std::string> existing_lines, source_lines;
    current->GetLines(section, &existing_lines, false);
    incoming.GetLines(section, &source_lines, false);
    std::map<std::string, CodeBlock> existing;
    for (const auto& block : Blocks(existing_lines))
      existing.emplace(block.name, block);
    for (const auto& block : Blocks(source_lines))
    {
      const auto it = existing.find(block.name);
      if (it != existing.end())
      {
        const std::string payload = Payload(it->second);
        if (payload == Payload(block))
          continue;
        const auto hash = QCryptographicHash::hash(QByteArray::fromStdString(payload),
                                                   QCryptographicHash::Sha256)
                              .toHex();
        if (outdated.contains(QString::fromLatin1(hash)))
        {
          ReplaceBlock(&existing_lines, block);
          changed = true;
        }
        else
        {
          custom_codes.insert(section + block.name);
          ++result->custom_entries_kept;
        }
        continue;
      }
      existing_lines.insert(existing_lines.end(), block.lines.begin(), block.lines.end());
      existing.emplace(block.name, block);
      changed = true;
    }
    if (!source_lines.empty())
      current->SetLines(section, std::move(existing_lines));
  }
  for (const auto& section : incoming.GetSections())
  {
    const auto& name = section.GetName();
    if (name == "Gecko" || name == "ActionReplay")
      continue;
    const bool enable = name == "Gecko_Enabled" || name == "ActionReplay_Enabled";
    const bool disable = name == "Gecko_Disabled" || name == "ActionReplay_Disabled";
    if (enable || disable)
    {
      const auto base = name.substr(0, name.find('_'));
      const auto opposite = base + (enable ? "_Disabled" : "_Enabled");
      std::vector<std::string> lines, source, other;
      current->GetLines(name, &lines, false);
      current->GetLines(opposite, &other, false);
      incoming.GetLines(name, &source, false);
      for (const auto& code : source)
      {
        if (code.empty() || code.front() != '$' || custom_codes.contains(base + code))
          continue;
        // Keep a user's explicit opt-out. The dialog installs profiles; existing controls turn off
        // individual codes. Known obsolete stock codes listed as disabled by a profile are retired.
        if (enable && std::ranges::find(other, code) != other.end())
        {
          ++result->custom_entries_kept;
          continue;
        }
        if (std::ranges::find(lines, code) == lines.end())
        {
          lines.push_back(code);
          changed = true;
        }
        if (disable)
        {
          const auto size = other.size();
          std::erase(other, code);
          changed |= size != other.size();
        }
        if (enable)
          result->needs_cheats = true;
      }
      current->SetLines(name, std::move(lines));
      if (disable)
        current->SetLines(opposite, std::move(other));
      continue;
    }
    for (const auto& [key, value] : section.GetValues())
    {
      std::string original;
      auto* destination = current->GetOrCreateSection(name);
      if (destination->Get(key, &original))
      {
        if (original != value)
          ++result->custom_entries_kept;
        continue;
      }
      destination->Set(key, value);
      changed = true;
    }
  }
  return changed;
}

InstallResult InstallProfiles(bool widescreen, bool compatibility)
{
  InstallResult result;
  if (!widescreen && !compatibility)
    return result;
  QFile manifest(ProfileRoot() + QStringLiteral("/manifest.json"));
  if (!manifest.open(QIODevice::ReadOnly))
  {
    result.errors.push_back(QObject::tr("The game-profile manifest could not be opened."));
    return result;
  }
  const auto document = QJsonDocument::fromJson(manifest.readAll());
  if (!document.isObject() || document.object().value(QStringLiteral("format")).toInt() != 1 ||
      !document.object().value(QStringLiteral("profiles")).isArray())
  {
    result.errors.push_back(QObject::tr("The game-profile manifest is invalid."));
    return result;
  }
  const QString game_directory = QString::fromStdString(File::GetUserPath(D_GAMESETTINGS_IDX));
  const QString backup_directory =
      QString::fromStdString(File::GetUserPath(D_CONFIG_IDX)) +
      QStringLiteral("DolphinXProfileBackups/") +
      QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz"));
  if (!QDir().mkpath(game_directory))
  {
    result.errors.push_back(QObject::tr("The game-settings directory could not be created."));
    return result;
  }
  const QRegularExpression game_id(QStringLiteral("^[A-Z0-9]{6}$"));
  for (const auto& item : document.object().value(QStringLiteral("profiles")).toArray())
  {
    const auto profile = item.toObject();
    const QString id = profile.value(QStringLiteral("id")).toString();
    if (!game_id.match(id).hasMatch() || id.startsWith(QStringLiteral("GNM")) ||
        id.startsWith(QStringLiteral("G5N")) || id.startsWith(QStringLiteral("GIK")))
      continue;
    const QString category = widescreen && compatibility ? QStringLiteral("combined") :
                             widescreen                  ? QStringLiteral("widescreen") :
                                                           QStringLiteral("compatibility");
    if (!profile.contains(category))
      continue;
    const auto asset = profile.value(category).toObject();
    QByteArray source_bytes;
    if (!ReadAsset(asset, &source_bytes))
    {
      result.errors.push_back(QObject::tr("%1: a profile file is missing or damaged.").arg(id));
      continue;
    }
    Common::IniFile source;
    const QString source_path =
        QDir(ProfileRoot()).filePath(asset.value(QStringLiteral("file")).toString());
    if (!source.Load(source_path.toStdString()))
    {
      result.errors.push_back(QObject::tr("%1: the profile could not be read.").arg(id));
      continue;
    }
    const QString target = QDir(game_directory).filePath(id + QStringLiteral(".ini"));
    Common::IniFile current;
    if (QFile::exists(target) && !current.Load(target.toStdString()))
    {
      result.errors.push_back(QObject::tr("%1: existing settings could not be read.").arg(id));
      continue;
    }
    const auto outdated = profile.value(QStringLiteral("replaces")).toArray();
    if (MergeProfile(&current, source, outdated, &result))
    {
      if (QFile::exists(target) &&
          (!QDir().mkpath(backup_directory) ||
           !QFile::copy(target, backup_directory + QLatin1Char('/') + id + QStringLiteral(".ini"))))
      {
        result.errors.push_back(
            QObject::tr("%1: existing settings could not be backed up.").arg(id));
        continue;
      }
      // IniFile::Save uses the project's atomic temporary-file/rename operation.
      if (!current.Save(target.toStdString()))
      {
        result.errors.push_back(QObject::tr("%1: game settings could not be saved.").arg(id));
        continue;
      }
      ++result.changed;
    }
    if (!compatibility)
      continue;
    for (const auto& texture_item : profile.value(QStringLiteral("textures")).toArray())
    {
      CopyRepairAsset(texture_item.toObject(), id,
                      QString::fromStdString(File::GetUserPath(D_HIRESTEXTURES_IDX)), &result);
    }
    InstallGraphicsMods(profile, id, backup_directory, &result);
  }
  return result;
}
}  // namespace

DolphinXSetupDialog::DolphinXSetupDialog(QWidget* parent) : QDialog(parent)
{
  setWindowTitle(tr("Welcome to DolphinX"));
  setMinimumWidth(560);
  auto* layout = new QVBoxLayout(this);
  auto* intro = new QLabel(tr("Choose which verified game profiles DolphinX should prepare. "
                              "Existing custom settings and code opt-outs are kept."),
                           this);
  intro->setWordWrap(true);
  layout->addWidget(intro);
  m_widescreen = new QCheckBox(tr("Install widescreen codes and HUD layouts"), this);
  m_compatibility = new QCheckBox(tr("Install per-game compatibility fixes"), this);
  m_vsync = new QCheckBox(tr("Prevent screen tearing (V-Sync)"), this);
  m_widescreen->setObjectName(QStringLiteral("dolphinx_widescreen_profiles"));
  m_compatibility->setObjectName(QStringLiteral("dolphinx_compatibility_profiles"));
  m_vsync->setObjectName(QStringLiteral("dolphinx_vsync"));
  m_widescreen->setToolTip(
      tr("Adds verified widescreen codes and HUD settings. "
         "Dolphin's cheat system is enabled when a selected profile needs codes."));
  m_compatibility->setToolTip(tr("Adds verified graphics and timing settings, including XFB fixes. "
                                 "Unchecked profile categories are left as configured."));
  m_vsync->setToolTip(tr("Synchronizes presentation with the display. This is a global setting."));
  auto& settings = Settings::GetQSettings();
  m_widescreen->setChecked(
      settings.value(QStringLiteral("DolphinX/InstallWidescreen"), true).toBool());
  m_compatibility->setChecked(
      settings.value(QStringLiteral("DolphinX/InstallCompatibility"), true).toBool());
  m_vsync->setChecked(settings.value(QStringLiteral("DolphinX/UseVSync"), true).toBool());
  layout->addWidget(m_widescreen);
  layout->addWidget(m_compatibility);
  layout->addWidget(m_vsync);
  auto* controls =
      new QLabel(tr("Change these later:\n"
                    "Codes: right-click a game > Properties > Gecko Codes or AR Codes\n"
                    "Per-game settings: Properties > Game Config > Editor\n"
                    "Graphics mods: Properties > Graphics Mods\n"
                    "V-Sync: Graphics > General\n\n"
                    "This setup can be reopened from Tools > DolphinX Game Setup.\n"
                    "An unchecked profile category does not remove existing settings."),
                 this);
  controls->setWordWrap(true);
  controls->setTextFormat(Qt::PlainText);
  layout->addWidget(controls);
  if (!QFile::exists(ProfileRoot() + QStringLiteral("/manifest.json")))
  {
    m_widescreen->setChecked(false);
    m_compatibility->setChecked(false);
    m_widescreen->setEnabled(false);
    m_compatibility->setEnabled(false);
    auto* missing = new QLabel(
        tr("Game profiles are not included in this copy. Use the complete DolphinX package "
           "to install them."),
        this);
    missing->setWordWrap(true);
    layout->addWidget(missing);
  }
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
  buttons->button(QDialogButtonBox::Cancel)->setText(tr("Set Up Later"));
  connect(buttons, &QDialogButtonBox::accepted, this, &DolphinXSetupDialog::Apply);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

void DolphinXSetupDialog::Apply()
{
  const bool widescreen = m_widescreen->isEnabled() && m_widescreen->isChecked();
  const bool compatibility = m_compatibility->isEnabled() && m_compatibility->isChecked();
  const auto result = InstallProfiles(widescreen, compatibility);
  if (!result.errors.isEmpty())
  {
    QMessageBox message(QMessageBox::Warning, tr("DolphinX Game Setup"),
                        tr("Some profiles could not be prepared. Your existing settings are backed "
                           "up before changes. Correct the errors and retry."),
                        QMessageBox::Ok, this);
    message.setDetailedText(result.errors.join(QLatin1Char('\n')));
    message.exec();
    return;
  }
  if (result.needs_cheats)
    Config::SetBase(Config::MAIN_ENABLE_CHEATS, true);
  Config::SetBase(Config::GFX_VSYNC, m_vsync->isChecked());
  Config::Save();
  auto& settings = Settings::GetQSettings();
  settings.setValue(QStringLiteral("DolphinX/InstallWidescreen"), widescreen);
  settings.setValue(QStringLiteral("DolphinX/InstallCompatibility"), compatibility);
  settings.setValue(QStringLiteral("DolphinX/UseVSync"), m_vsync->isChecked());
  settings.setValue(SETUP_KEY, SETUP_VERSION);
  settings.sync();
  if (settings.status() != QSettings::NoError)
  {
    settings.remove(SETUP_KEY);
    QMessageBox::warning(this, tr("DolphinX Game Setup"), tr("Setup choices could not be saved."));
    return;
  }
  accept();
}

void DolphinX::ShowSetup(QWidget* parent, bool force)
{
  if (!force && Settings::GetQSettings().value(SETUP_KEY, 0).toInt() >= SETUP_VERSION)
    return;
  if (Core::GetState(Core::System::GetInstance()) != Core::State::Uninitialized)
  {
    if (force)
      QMessageBox::information(parent, QObject::tr("DolphinX Game Setup"),
                               QObject::tr("Stop emulation before installing game profiles."));
    return;
  }
  DolphinXSetupDialog dialog(parent);
  dialog.exec();
}
