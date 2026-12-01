// SPDX-License-Identifier: MIT
#include "QtPrivateRoom.h"

#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

namespace WiiDS
{
namespace
{
const char RoomName[] = "WiiDSPrivateRoom";

QString StageLabel(LinkStage stage)
{
    switch (stage)
    {
    case LinkStage::Empty: return QObject::tr("Open");
    case LinkStage::InRoom: return QObject::tr("In room. Waiting for the Wii game.");
    case LinkStage::WiiSearching: return QObject::tr("Wii searching for the DS.");
    case LinkStage::DSReplied: return QObject::tr("DS radio replied.");
    case LinkStage::GameTraffic: return QObject::tr("Exchanging game data.");
    }
    return {};
}

class Dialog final : public QDialog
{
public:
    Dialog(QWidget* parent, bool wii, PrepareRoom prepare)
        : QDialog(parent), m_wii(wii), m_prepare(std::move(prepare))
    {
        setObjectName(QString::fromLatin1(RoomName));
        setWindowTitle(tr("Private Room"));
        setMinimumWidth(475);
        auto* layout = new QVBoxLayout(this);
        auto* help = new QLabel(wii
            ? tr("Link the Wii game in Dolphin with a DS game in melonDS.")
            : tr("Link your DS game with a Wii game running in Dolphin."), this);
        help->setWordWrap(true);
        layout->addWidget(help);

        m_tabs = new QTabWidget(this);
        AddPage(true);
        AddPage(false);
        m_tabs->setCurrentIndex(wii ? 0 : 1);
        layout->addWidget(m_tabs);

        auto* status = new QGroupBox(tr("Connection status"), this);
        auto* statusLayout = new QFormLayout(status);
        m_state = new QLabel(status);
        statusLayout->addRow(m_state);
        for (unsigned index = 0; index < Seats; ++index)
        {
            m_players[index] = new QLabel(status);
            m_playerLabels[index] = new QLabel(tr("Player %1").arg(index + 1), status);
            statusLayout->addRow(m_playerLabels[index], m_players[index]);
        }
        m_detail = new QLabel(status);
        m_detail->setWordWrap(true);
        statusLayout->addRow(m_detail);
        layout->addWidget(status);

        auto* actions = new QHBoxLayout;
        m_disconnect = new QPushButton(tr("Disconnect"), this);
        connect(m_disconnect, &QPushButton::clicked, this, [this] {
            m_worker.request_stop();
            m_disconnect->setEnabled(false);
            m_detail->setText(tr("Disconnecting…"));
        });
        actions->addWidget(m_disconnect);
        actions->addStretch();
        auto* hide = new QPushButton(tr("Hide"), this);
        connect(hide, &QPushButton::clicked, this, &QWidget::hide);
        actions->addWidget(hide);
        layout->addLayout(actions);

        connect(m_tabs, &QTabWidget::currentChanged, this, [this] { Refresh(); });
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { Poll(); });
        timer->start(100);
        Refresh();
    }

private:
    struct Page
    {
        QLineEdit* ip = nullptr;
        QComboBox* hostIp = nullptr;
        QSpinBox* port = nullptr;
        QSpinBox* player = nullptr;
        QLineEdit* passphrase = nullptr;
    };

    void AddPage(bool host)
    {
        auto& page = m_pages[host ? 0 : 1];
        auto* widget = new QWidget(m_tabs);
        auto* form = new QFormLayout(widget);
        if (host)
        {
            page.hostIp = new QComboBox(widget);
            for (const auto& ip : LocalIPv4Addresses())
                page.hostIp->addItem(QString::fromStdWString(ip));
            form->addRow(tr("Host IPv4"), page.hostIp);
        }
        else
        {
            page.ip = new QLineEdit(widget);
            page.ip->setMaxLength(15);
            page.ip->setPlaceholderText(tr("IPv4 address shown on the host"));
            form->addRow(tr("Host IPv4"), page.ip);
        }
        page.port = new QSpinBox(widget);
        page.port->setRange(1024, 65535);
        page.port->setValue(DefaultPort);
        form->addRow(tr("UDP port"), page.port);

        page.passphrase = new QLineEdit(widget);
        page.passphrase->setEchoMode(QLineEdit::Password);
        page.passphrase->setMaxLength(256);
        page.passphrase->setPlaceholderText(tr("At least 12 characters"));
        form->addRow(tr("Passphrase"), page.passphrase);

        if (!m_wii && !host)
        {
            page.player = new QSpinBox(widget);
            page.player->setRange(1, Seats);
            page.player->setValue(1);
            form->addRow(tr("Player slot"), page.player);
        }
        auto* button = new QPushButton(host ? tr("Host Room") : tr("Join Room"), widget);
        connect(button, &QPushButton::clicked, this, [this, host] { Begin(host); });
        connect(page.passphrase, &QLineEdit::returnPressed, button, &QPushButton::click);
        form->addRow(button);
        m_tabs->addTab(widget, host ? tr("Host") : tr("Join"));
    }

    void Begin(bool host)
    {
        if (m_worker.joinable())
            return;
        const auto& page = m_pages[host ? 0 : 1];
        const auto ip = host ? page.hostIp->currentText() : page.ip->text().trimmed();
        auto passphrase = page.passphrase->text().toUtf8();
        const auto parts = ip.split(QLatin1Char('.'));
        if (parts.size() != 4 || !std::all_of(parts.cbegin(), parts.cend(), [](const QString& part) {
                bool valid = false;
                const auto octet = part.toUInt(&valid);
                return valid && part == QString::number(octet) && octet <= 255;
            }) || ip == QStringLiteral("0.0.0.0"))
        {
            m_detail->setText(tr("Enter the host computer's IPv4 address."));
            return;
        }
        if (page.passphrase->text().size() < 12 || passphrase.size() > 256)
        {
            m_detail->setText(tr("Enter a passphrase of at least 12 characters and at most 256 UTF-8 bytes."));
            return;
        }
        const auto seat = page.player ? static_cast<unsigned>(page.player->value() - 1) : 0;
        RoomOptions options{host, ip.toStdString(), static_cast<unsigned short>(page.port->value()),
                            seat, passphrase.toStdString(), false, m_wii};
        const auto error = m_prepare(options);
        if (!error.isEmpty())
        {
            m_detail->setText(error);
            return;
        }
        m_hosting = host;
        m_seat = seat;
        m_status = {Phase::Opening, host ? "Opening the room…" : "Connecting to the host…"};
        Publish(m_status);
        m_finished = false;
        m_worker = std::jthread([this, options = std::move(options)](std::stop_token stop) mutable {
            try
            {
                Emulator unused;
                RunRoom(std::move(options), unused, stop, [this](const RoomStatus& status) { Publish(status); });
                Publish({Phase::Closed, "Room closed."});
            }
            catch (const std::exception& error)
            {
                Publish({Phase::Error, error.what()});
            }
            m_finished = true;
        });
        Refresh();
    }

    void Publish(const RoomStatus& status)
    {
        const std::lock_guard lock(m_mutex);
        m_update = status;
    }

    void Poll()
    {
        const bool ended = m_worker.joinable() && m_finished;
        if (ended)
            m_worker.join();
        RoomStatus next;
        {
            const std::lock_guard lock(m_mutex);
            next = m_update;
        }
        if (ended || next != m_status)
        {
            m_status = std::move(next);
            Refresh();
        }
    }

    void Refresh()
    {
        const bool running = m_worker.joinable();
        const bool host = running ? m_hosting : m_tabs->currentIndex() == 0;
        m_tabs->setEnabled(!running);
        m_disconnect->setEnabled(running && !m_worker.get_stop_token().stop_requested());
        const unsigned visible = m_wii && host ? Seats : 1;
        QString headline;
        switch (m_status.phase)
        {
        case Phase::Idle:
        case Phase::Closed: headline = tr("Room closed"); break;
        case Phase::Opening: headline = tr("Starting…"); break;
        case Phase::Hosting:
        {
            const auto count = std::count_if(m_status.players.cbegin(), m_status.players.cend(),
                [](const SlotStatus& slot) { return slot.stage != LinkStage::Empty; });
            headline = tr("Room open · %1 / %2 connected").arg(count).arg(visible);
            break;
        }
        case Phase::Joining: headline = tr("Waiting for the host"); break;
        case Phase::Connected: headline = tr("Connected to the room"); break;
        case Phase::Reconnecting: headline = tr("Reconnecting"); break;
        case Phase::Error: headline = tr("Room connection failed"); break;
        }
        m_state->setText(headline);
        for (unsigned index = 0; index < Seats; ++index)
        {
            m_playerLabels[index]->setVisible(index < visible);
            m_players[index]->setVisible(index < visible);
            const auto& slot = m_status.players[host ? index : m_seat];
            auto description = StageLabel(slot.stage);
            if (slot.replies)
                description += tr(" %1 replies").arg(static_cast<qulonglong>(slot.replies));
            m_playerLabels[index]->setText(m_wii && host ? tr("DS player %1").arg(index + 1)
                                                        : tr("Wii–DS link"));
            m_players[index]->setText(description);
        }
        const auto detail = QString::fromStdString(m_status.message);
        m_detail->setText(detail.isEmpty() ? tr("Start the link in the Wii game, then choose Connect to Wii on the DS.")
                                          : detail);
    }

    bool m_wii;
    PrepareRoom m_prepare;
    bool m_hosting = false;
    unsigned m_seat = 0;
    QTabWidget* m_tabs = nullptr;
    QPushButton* m_disconnect = nullptr;
    QLabel* m_state = nullptr;
    QLabel* m_detail = nullptr;
    std::array<Page, 2> m_pages;
    std::array<QLabel*, Seats> m_players{};
    std::array<QLabel*, Seats> m_playerLabels{};
    RoomStatus m_status, m_update;
    std::mutex m_mutex;
    std::atomic<bool> m_finished = false;
    std::jthread m_worker;
};
}

void ShowPrivateRoom(QWidget* parent, bool wii, PrepareRoom prepare)
{
    auto* dialog = parent->findChild<QDialog*>(QString::fromLatin1(RoomName), Qt::FindDirectChildrenOnly);
    if (!dialog)
        dialog = new Dialog(parent, wii, std::move(prepare));
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
}
