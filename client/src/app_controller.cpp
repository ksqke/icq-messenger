#include "icq/client/app_controller.h"

#include "icq/client/chat_model.h"
#include "icq/client/chat_window.h"
#include "icq/client/client_link.h"
#include "icq/client/contact_list_model.h"
#include "icq/client/login_dialog.h"
#include "icq/client/local_store.h"
#include "icq/client/main_window.h"
#include "icq/client/outbox.h"
#include "icq/client/transfer_manager.h"

#include <QDateTime>
#include <algorithm>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QMessageBox>
#include <QTimer>
#include <QTimeZone>
#include <QUuid>

namespace icq::client {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

qint64 idValue(const QJsonValue& value)
{
    return static_cast<qint64>(value.toDouble());
}

Contact contactFromJson(const QJsonObject& json)
{
    Contact contact;
    contact.uin = idValue(json.value(QStringLiteral("uin")));
    contact.nickname = json.value(QStringLiteral("nickname")).toString();
    contact.alias = json.value(QStringLiteral("alias")).toString();
    contact.status = json.value(QStringLiteral("status"))
                         .toString(QStringLiteral("offline"));
    contact.lastSeen =
        idValue(json.value(QStringLiteral("last_seen")));
    contact.blocked = json.value(QStringLiteral("is_blocked")).toBool();
    return contact;
}

FileInfo fileFromJson(const QJsonObject& json)
{
    FileInfo file;
    file.transferId = idValue(json.value(QStringLiteral("transfer_id")));
    file.filename = json.value(QStringLiteral("filename")).toString();
    file.size = idValue(json.value(QStringLiteral("size")));
    file.mime = json.value(QStringLiteral("mime")).toString();
    file.sha256 = json.value(QStringLiteral("sha256")).toString();
    file.status = json.value(QStringLiteral("status")).toString();
    return file;
}

ChatMessage messageFromJson(const QJsonObject& json)
{
    ChatMessage message;
    message.serverId = idValue(json.value(QStringLiteral("server_id")));
    message.clientMsgId =
        json.value(QStringLiteral("client_msg_id")).toString();
    message.fromUin = idValue(json.value(QStringLiteral("from_uin")));
    message.toUin = idValue(json.value(QStringLiteral("to_uin")));
    message.body = json.value(QStringLiteral("body")).toString();
    message.isFile =
        json.value(QStringLiteral("msg_type")).toString()
        == QLatin1String("file");
    message.sentAt = idValue(json.value(QStringLiteral("sent_at")));
    message.delivered =
        !json.value(QStringLiteral("delivered_at")).isNull();
    message.read = !json.value(QStringLiteral("read_at")).isNull();
    if (message.isFile) {
        message.file =
            fileFromJson(json.value(QStringLiteral("file")).toObject());
    }
    return message;
}

} // namespace

AppController::AppController(QObject* parent)
    : QObject(parent)
    , m_transfers(std::make_unique<TransferManager>(m_link))
{
    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout,
            this, &AppController::reconnectNow);

    connect(&m_link, &ClientLink::connected,
            this, &AppController::onConnected);
    connect(&m_link, &ClientLink::disconnected,
            this, &AppController::onDisconnected);
    connect(&m_link, &ClientLink::eventReceived,
            this, &AppController::onEvent);
    connect(&m_link, &ClientLink::transportError, this,
            [this](const QString& message) {
                if (m_reconnecting && !m_online) {
                    m_reconnecting = false;
                    scheduleReconnect();
                    return;
                }
                if (m_main) {
                    m_main->showBanner(
                        QStringLiteral("Ошибка сети: %1").arg(message), true);
                } else if (m_login) {
                    m_login->showError(
                        QStringLiteral("Ошибка сети: %1").arg(message));
                }
            });

    connect(m_transfers.get(), &TransferManager::uploadStarted, this,
            [this](qint64 transferId, qint64 toUin,
                   const QString& clientMsgId, const QString&, qint64) {
                m_transferPeer.insert(transferId, toUin);
                ChatWindow* chat = chatFor(toUin);
                if (!chat) {
                    return;
                }
                chat->model()->setFileTransferId(clientMsgId, transferId);
                chat->model()->setFileStatus(transferId,
                                             QStringLiteral("uploading"));
                const int row = chat->model()->rowOfTransfer(transferId);
                if (row >= 0) {
                    persistMessage(toUin, chat->model()->at(row));
                }
            });
    connect(m_transfers.get(), &TransferManager::uploadProgress, this,
            [this](qint64 transferId, qint64 sent, qint64) {
                if (ChatWindow* chat = chatOfTransfer(transferId)) {
                    chat->model()->setFileProgress(transferId, sent);
                }
            });
    connect(m_transfers.get(), &TransferManager::uploadFinished, this,
            [this](qint64 transferId, qint64 serverId, qint64 sentAt) {
                ChatWindow* chat = chatOfTransfer(transferId);
                if (!chat) {
                    return;
                }
                const int row = chat->model()->rowOfTransfer(transferId);
                if (row >= 0) {
                    const ChatMessage message = chat->model()->at(row);
                    chat->model()->setServerId(message.clientMsgId, serverId,
                                               sentAt);
                    persistMessage(message.toUin, chat->model()->at(row));
                }
                chat->model()->setFileStatus(transferId,
                                             QStringLiteral("stored"));
                persistFileStatus(m_transferPeer.value(transferId),
                                  transferId, QStringLiteral("stored"));
            });
    connect(m_transfers.get(), &TransferManager::downloadStarted, this,
            [this](qint64 transferId, const QString&, qint64) {
                if (ChatWindow* chat = chatOfTransfer(transferId)) {
                    chat->model()->setFileStatus(transferId,
                                                 QStringLiteral("downloading"));
                }
            });
    connect(m_transfers.get(), &TransferManager::downloadProgress, this,
            [this](qint64 transferId, qint64 received, qint64) {
                if (ChatWindow* chat = chatOfTransfer(transferId)) {
                    chat->model()->setFileProgress(transferId, received);
                }
            });
    connect(m_transfers.get(), &TransferManager::downloadFinished, this,
            [this](qint64 transferId, const QString& path) {
                if (ChatWindow* chat = chatOfTransfer(transferId)) {
                    chat->model()->setFileStatus(transferId,
                                                 QStringLiteral("completed"));
                    chat->model()->setFileLocalPath(transferId, path);
                    persistFileStatus(m_transferPeer.value(transferId),
                                      transferId,
                                      QStringLiteral("completed"), path);
                    chat->showBanner(
                        QStringLiteral("Файл сохранён: %1").arg(path));
                }
            });
    connect(m_transfers.get(), &TransferManager::transferFailed, this,
            [this](qint64 transferId, const QString& message) {
                if (transferId > 0) {
                    if (ChatWindow* chat = chatOfTransfer(transferId)) {
                        chat->model()->setFileStatus(transferId,
                                                     QStringLiteral("failed"));
                        chat->model()->setFileError(transferId, message);
                        chat->showBanner(
                            QStringLiteral("Передача не удалась: %1")
                                .arg(message),
                            true);
                    }
                    return;
                }
                reportError(QStringLiteral("Передача не удалась: %1")
                                .arg(message));
            });
}

AppController::~AppController()
{
    if (m_reconnectTimer) {
        m_reconnectTimer->stop();
    }
    qDeleteAll(m_chats);
}

void AppController::start()
{
    showLogin();
}

void AppController::showLogin()
{
    if (!m_login) {
        m_login = new LoginDialog;
        m_login->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_login, &LoginDialog::loginRequested,
                this, &AppController::onLoginRequested);
        connect(m_login, &LoginDialog::registerRequested,
                this, &AppController::onRegisterRequested);
        connect(m_login, &QObject::destroyed, this,
                [this]() { m_login = nullptr; });
    }
    m_login->show();
    m_login->raise();
    m_login->activateWindow();
}

void AppController::onLoginRequested(const QString& host, quint16 port,
                                     qint64 uin, const QString& password)
{
    if (m_login) {
        m_login->setBusy(true);
        m_login->showInfo(QStringLiteral("Подключение к %1:%2…")
                              .arg(host)
                              .arg(port));
    }

    m_host = host;
    m_port = port;
    m_password = password;
    m_reconnectAttempts = 0;
    m_loggingOut = false;

    beginConnection(host, port,
                    [this, uin, password]() { doLogin(uin, password, false); });
}

void AppController::onRegisterRequested(const QString& host, quint16 port,
                                        const QString& nickname,
                                        const QString& password)
{
    if (m_login) {
        m_login->setBusy(true);
        m_login->showInfo(QStringLiteral("Создание аккаунта…"));
    }

    m_host = host;
    m_port = port;
    m_password = password;
    m_reconnectAttempts = 0;
    m_loggingOut = false;

    beginConnection(host, port, [this, nickname, password]() {
        doRegister(nickname, password);
    });
}

void AppController::beginConnection(const QString& host, quint16 port,
                                    std::function<void()> onReady)
{
    m_onConnected = std::move(onReady);
    m_link.connectToServer(host, port);
}

void AppController::onConnected()
{
    if (m_onConnected) {
        auto action = std::move(m_onConnected);
        m_onConnected = nullptr;
        action();
    }
}

void AppController::doLogin(qint64 uin, const QString& password,
                            bool reconnecting)
{
    m_link.request(
        QStringLiteral("auth.login"),
        QJsonObject{{QStringLiteral("uin"), static_cast<double>(uin)},
                    {QStringLiteral("password"), password}},
        [this, password, reconnecting](const RpcReply& reply) {
            if (!reply.ok) {
                m_link.disconnectFromServer();
                if (reconnecting) {
                    m_reconnecting = false;
                    m_loggingOut = true;
                    resetSession();
                    showLogin();
                    if (m_login) {
                        m_login->setBusy(false);
                        m_login->showError(
                            QStringLiteral("Не удалось восстановить сессию: %1")
                                .arg(reply.errorMessage));
                    }
                    return;
                }
                if (m_login) {
                    m_login->setBusy(false);
                    m_login->showError(
                        reply.errorCode == QLatin1String("AUTH_FAILED")
                            ? QStringLiteral("Неверный UIN или пароль.")
                            : QStringLiteral("Не удалось войти: %1")
                                  .arg(reply.errorMessage));
                }
                return;
            }
            m_password = password;
            m_reconnecting = false;
            m_reconnectAttempts = 0;
            enterSession(reply.payload);
        });
}

void AppController::doRegister(const QString& nickname,
                               const QString& password)
{
    m_link.request(
        QStringLiteral("auth.register"),
        QJsonObject{{QStringLiteral("nickname"), nickname},
                    {QStringLiteral("password"), password}},
        [this, password](const RpcReply& reply) {
            if (!reply.ok) {
                if (m_login) {
                    m_login->setBusy(false);
                    m_login->showError(
                        QStringLiteral("Не удалось зарегистрироваться: %1")
                            .arg(reply.errorMessage));
                }
                m_link.disconnectFromServer();
                return;
            }

            const qint64 uin =
                idValue(reply.payload.value(QStringLiteral("uin")));
            if (m_login) {
                m_login->showInfo(
                    QStringLiteral("Аккаунт создан, ваш UIN %1. Входим…")
                        .arg(uin));
            }
            doLogin(uin, password, false);
        });
}

void AppController::enterSession(const QJsonObject& loginPayload)
{
    const QJsonObject profile =
        loginPayload.value(QStringLiteral("profile")).toObject();
    m_selfUin = idValue(profile.value(QStringLiteral("uin")));
    m_nickname = profile.value(QStringLiteral("nickname")).toString();

    m_contacts.clear();
    const QJsonArray contacts =
        loginPayload.value(QStringLiteral("contacts")).toArray();
    for (const QJsonValue& value : contacts) {
        m_contacts.append(contactFromJson(value.toObject()));
    }

    m_online = true;

    if (m_storeUin != m_selfUin) {
        m_store = std::make_unique<LocalStore>(
            LocalStore::pathForUser(m_selfUin));
        QString storeError;
        if (!m_store->open(&storeError)) {
            m_store.reset();
        }
        m_storeUin = m_selfUin;
    }

    if (m_login) {
        m_login->setBusy(false);
        m_login->hide();
        m_login->deleteLater();
        m_login = nullptr;
    }

    if (m_main) {
        // Переподключение: окна уже есть, обновляем данные.
        m_main->contacts()->setContacts(m_contacts);
        m_main->setConnectionState(QStringLiteral("подключено"), true);
        m_main->showBanner(QString());
        flushOutbox();
        loadOfflineMessages();
        return;
    }

    m_main = new MainWindow(m_selfUin, m_nickname);
    m_main->contacts()->setContacts(m_contacts);
    m_main->setSelfStatus(
        profile.value(QStringLiteral("status"))
            .toString(QStringLiteral("online")));
    m_main->setConnectionState(QStringLiteral("подключено"), true);

    connect(m_main, &MainWindow::statusChangeRequested, this,
            [this](const QString& status) {
                m_link.request(
                    QStringLiteral("presence.set_status"),
                    QJsonObject{{QStringLiteral("status"), status}},
                    [this](const RpcReply& reply) {
                        if (!reply.ok && m_main) {
                            m_main->showBanner(
                                QStringLiteral("Не удалось сменить статус: %1")
                                    .arg(reply.errorMessage),
                                true);
                        }
                    });
            });
    connect(m_main, &MainWindow::addContactRequested, this,
            [this](qint64 uin, const QString& alias) {
                QJsonObject payload{
                    {QStringLiteral("uin"), static_cast<double>(uin)}};
                if (!alias.isEmpty()) {
                    payload.insert(QStringLiteral("alias"), alias);
                }
                m_link.request(
                    QStringLiteral("contacts.add"), payload,
                    [this](const RpcReply& reply) {
                        if (!reply.ok) {
                            reportError(
                                QStringLiteral("Не удалось добавить контакт: %1")
                                    .arg(reply.errorMessage));
                            return;
                        }
                        const Contact contact = contactFromJson(
                            reply.payload.value(QStringLiteral("contact"))
                                .toObject());
                        m_contacts.append(contact);
                        if (m_main) {
                            m_main->contacts()->upsert(contact);
                            m_main->selectContact(contact.uin);
                            m_main->showBanner(
                                QStringLiteral("Контакт %1 добавлен.")
                                    .arg(contact.displayName()));
                        }
                    });
            });
    connect(m_main, &MainWindow::removeContactRequested, this,
            [this](qint64 uin) {
                m_link.request(
                    QStringLiteral("contacts.remove"),
                    QJsonObject{{QStringLiteral("uin"),
                                 static_cast<double>(uin)}},
                    [this, uin](const RpcReply& reply) {
                        if (!reply.ok) {
                            reportError(
                                QStringLiteral("Не удалось удалить контакт: %1")
                                    .arg(reply.errorMessage));
                            return;
                        }
                        for (int i = 0; i < m_contacts.size(); ++i) {
                            if (m_contacts.at(i).uin == uin) {
                                m_contacts.removeAt(i);
                                break;
                            }
                        }
                        if (m_main) {
                            m_main->contacts()->removeByUin(uin);
                        }
                    });
            });
    connect(m_main, &MainWindow::blockChangeRequested, this,
            [this](qint64 uin, bool blocked) {
                m_link.request(
                    QString(blocked ? QStringLiteral("contacts.block")
                             : QStringLiteral("contacts.unblock")),
                    QJsonObject{{QStringLiteral("uin"),
                                 static_cast<double>(uin)}},
                    [this, uin, blocked](const RpcReply& reply) {
                        if (!reply.ok) {
                            reportError(
                                QStringLiteral("Не удалось изменить блокировку: %1")
                                    .arg(reply.errorMessage));
                            return;
                        }
                        for (Contact& contact : m_contacts) {
                            if (contact.uin == uin) {
                                contact.blocked = blocked;
                                contact.status = blocked
                                    ? QStringLiteral("offline")
                                    : contact.status;
                                break;
                            }
                        }
                        if (m_main) {
                            m_main->contacts()->setBlocked(uin, blocked);
                        }
                    });
            });
    connect(m_main, &MainWindow::chatRequested, this,
            [this](qint64 uin) {
                const int row = m_main ? m_main->contacts()->rowOf(uin) : -1;
                const Contact contact = row >= 0
                    ? m_main->contacts()->contactAt(row)
                    : Contact{};
                openChat(uin, contact.displayName().isEmpty()
                                 ? QStringLiteral("UIN %1").arg(uin)
                                 : contact.displayName());
            });
    connect(m_main, &MainWindow::refreshRequested, this,
            [this]() { loadContacts(); });
    connect(m_main, &MainWindow::logoutRequested, this, [this]() {
        m_loggingOut = true;
        m_reconnectTimer->stop();
        m_outbox.clear();
        m_link.request(QStringLiteral("auth.logout"), QJsonObject{},
                       [this](const RpcReply&) {
                           m_link.disconnectFromServer();
                           resetSession();
                           showLogin();
                       });
    });
    connect(m_main, &QObject::destroyed, this, [this]() { m_main = nullptr; });

    m_main->show();
    flushOutbox();
    loadOfflineMessages();
}

void AppController::loadContacts()
{
    m_link.request(
        QStringLiteral("contacts.get"), QJsonObject{},
        [this](const RpcReply& reply) {
            if (!reply.ok) {
                reportError(QStringLiteral("Не удалось получить контакты: %1")
                                .arg(reply.errorMessage));
                return;
            }
            QList<Contact> contacts;
            const QJsonArray array =
                reply.payload.value(QStringLiteral("contacts")).toArray();
            for (const QJsonValue& value : array) {
                contacts.append(contactFromJson(value.toObject()));
            }
            m_contacts = contacts;
            if (m_main) {
                m_main->contacts()->setContacts(contacts);
            }
            for (auto it = m_chats.begin(); it != m_chats.end(); ++it) {
                for (const Contact& contact : contacts) {
                    if (contact.uin == it.key()) {
                        it.value()->setPeerStatus(contact.status);
                        it.value()->setPeerName(contact.displayName());
                        break;
                    }
                }
            }
        });
}

void AppController::loadOfflineMessages(qint64 afterId)
{
    QJsonObject payload{{QStringLiteral("limit"), 100}};
    if (afterId > 0) {
        payload.insert(QStringLiteral("after_id"),
                       static_cast<double>(afterId));
    }

    m_link.request(
        QStringLiteral("messages.offline"), payload,
        [this](const RpcReply& reply) {
            if (!reply.ok) {
                return;
            }
            const QJsonArray messages =
                reply.payload.value(QStringLiteral("messages")).toArray();
            QList<qint64> delivered;
            qint64 lastId = 0;

            for (const QJsonValue& value : messages) {
                const QJsonObject json = value.toObject();
                const ChatMessage message = messageFromJson(json);
                lastId = qMax(lastId, message.serverId);
                if (message.fromUin == m_selfUin) {
                    continue;
                }
                handleIncomingMessage(json);
                if (message.serverId > 0) {
                    delivered.append(message.serverId);
                }
            }

            if (!delivered.isEmpty()) {
                sendDelivered(delivered);
            }

            if (reply.payload.value(QStringLiteral("has_more")).toBool()) {
                loadOfflineMessages(lastId);
            }
        });
}

void AppController::sendDelivered(const QList<qint64>& serverIds)
{
    QJsonArray ids;
    for (qint64 id : serverIds) {
        ids.append(static_cast<double>(id));
    }
    m_link.request(QStringLiteral("messages.delivered"),
                   QJsonObject{{QStringLiteral("server_ids"), ids}},
                   nullptr);
}

ChatWindow* AppController::chatFor(qint64 peerUin) const
{
    return m_chats.value(peerUin, nullptr);
}

ChatWindow* AppController::openChat(qint64 peerUin, const QString& title,
                                    bool loadHistory)
{
    if (ChatWindow* existing = chatFor(peerUin)) {
        existing->show();
        existing->raise();
        existing->activateWindow();
        return existing;
    }

    ChatWindow* chat = new ChatWindow(m_selfUin, peerUin, title);
    m_chats.insert(peerUin, chat);

    for (const Contact& contact : m_contacts) {
        if (contact.uin == peerUin) {
            chat->setPeerStatus(contact.status);
            chat->setPeerName(contact.displayName());
            break;
        }
    }

    connect(chat, &ChatWindow::textSubmitted, this,
            [this, peerUin](const QString& body,
                            const QString& clientMsgId) {
                sendText(peerUin, body, clientMsgId);
            });
    connect(chat, &ChatWindow::fileSubmitted, this,
            [this, peerUin](const QString& path,
                            const QString& clientMsgId) {
                sendFile(peerUin, path, clientMsgId);
            });
    connect(chat, &ChatWindow::downloadRequested, this,
            [this, peerUin](qint64 transferId, const QString& filename,
                            qint64 size, const QString& sha256) {
                m_transferPeer.insert(transferId, peerUin);
                if (ChatWindow* window = chatOfTransfer(transferId)) {
                    window->model()->setFileStatus(
                        transferId, QStringLiteral("downloading"));
                }
                m_transfers->download(transferId, filename, size, sha256);
            });
    connect(chat, &ChatWindow::rejectRequested, this,
            [this](qint64 transferId) {
                m_transfers->reject(transferId);
                if (ChatWindow* window = chatOfTransfer(transferId)) {
                    window->model()->setFileStatus(
                        transferId, QStringLiteral("rejected"));
                }
            });
    connect(chat, &ChatWindow::readUpTo, this,
            [this, peerUin](qint64 serverId) {
                if (serverId <= m_readCursor.value(peerUin, 0)) {
                    return;
                }
                m_readCursor.insert(peerUin, serverId);
                if (m_store) {
                    m_store->markRead(peerUin, serverId);
                }
                m_link.request(
                    QStringLiteral("messages.read"),
                    QJsonObject{
                        {QStringLiteral("peer_uin"),
                         static_cast<double>(peerUin)},
                        {QStringLiteral("up_to_server_id"),
                         static_cast<double>(serverId)}},
                    nullptr);
            });
    connect(chat, &ChatWindow::closed, this,
            [this](qint64 uin) { m_chats.remove(uin); });
    connect(chat, &QObject::destroyed, this,
            [this, peerUin]() { m_chats.remove(peerUin); });

    chat->show();

    if (m_store) {
        const QList<ChatMessage> cached = m_store->loadDialog(peerUin);
        for (const ChatMessage& message : cached) {
            chat->appendMessage(message);
        }
        if (!cached.isEmpty()) {
            return chat;
        }
    }

    if (loadHistory) {
        m_link.request(
            QStringLiteral("messages.history"),
            QJsonObject{{QStringLiteral("peer_uin"),
                         static_cast<double>(peerUin)},
                        {QStringLiteral("limit"), 50}},
            [this, chat](const RpcReply& reply) {
                if (!reply.ok) {
                    return;
                }
                const QJsonArray messages =
                    reply.payload.value(QStringLiteral("messages")).toArray();
                for (int i = static_cast<int>(messages.size()) - 1; i >= 0;
                     --i) {
                    const ChatMessage message =
                        messageFromJson(messages.at(i).toObject());
                    if (message.serverId > 0
                        && chat->model()->rowOfServerId(message.serverId)
                               >= 0) {
                        continue;
                    }
                    chat->appendMessage(message);
                    persistMessage(chat->peerUin(), message);
                }
            });
    }

    return chat;
}

void AppController::handleIncomingMessage(const QJsonObject& json)
{
    const ChatMessage message = messageFromJson(json);
    const qint64 peerUin =
        message.fromUin == m_selfUin ? message.toUin : message.fromUin;

    QString title = QStringLiteral("UIN %1").arg(peerUin);
    for (const Contact& contact : m_contacts) {
        if (contact.uin == peerUin) {
            title = contact.displayName();
            break;
        }
    }

    ChatWindow* chat = openChat(peerUin, title);
    if (chat->model()->rowOfServerId(message.serverId) >= 0) {
        return;
    }
    chat->appendMessage(message);
    persistMessage(peerUin, message);

    if (message.fromUin != m_selfUin && message.serverId > 0) {
        sendDelivered({message.serverId});
    }
}

void AppController::sendText(qint64 peerUin, const QString& body,
                             const QString& clientMsgId)
{
    ChatWindow* chat = chatFor(peerUin);
    if (!chat) {
        return;
    }

    ChatMessage local;
    local.clientMsgId = clientMsgId;
    local.fromUin = m_selfUin;
    local.toUin = peerUin;
    local.body = body;
    local.sentAt = nowMs();
    chat->appendMessage(local);
    persistMessage(peerUin, local);

    transmitText(peerUin, body, clientMsgId);
}

void AppController::transmitText(qint64 peerUin, const QString& body,
                                 const QString& clientMsgId)
{
    if (!m_link.isConnected()) {
        m_outbox.enqueue(Outbox::Item{peerUin, clientMsgId, body, {}, false});
        if (ChatWindow* window = chatFor(peerUin)) {
            window->showBanner(QStringLiteral(
                "Нет связи: сообщение уйдёт после переподключения."));
        }
        return;
    }

    m_link.request(
        QStringLiteral("messages.send"),
        QJsonObject{{QStringLiteral("to_uin"), static_cast<double>(peerUin)},
                    {QStringLiteral("client_msg_id"), clientMsgId},
                    {QStringLiteral("body"), body}},
        [this, peerUin, clientMsgId, body](const RpcReply& reply) {
            ChatWindow* window = chatFor(peerUin);
            if (!reply.ok) {
                if (reply.errorCode == QLatin1String("NOT_CONNECTED")
                    || reply.errorCode == QLatin1String("DISCONNECTED")) {
                    m_outbox.enqueue(Outbox::Item{peerUin, clientMsgId, body,
                                                  {}, false});
                    if (window) {
                        window->showBanner(QStringLiteral(
                            "Нет связи: сообщение уйдёт после переподключения."));
                    }
                    return;
                }
                if (window) {
                    window->showBanner(
                        QStringLiteral("Сообщение не отправлено: %1")
                            .arg(reply.errorMessage),
                        true);
                }
                return;
            }
            if (!window) {
                return;
            }
            window->model()->setServerId(
                clientMsgId,
                idValue(reply.payload.value(QStringLiteral("server_id"))),
                idValue(reply.payload.value(QStringLiteral("sent_at"))));
        });
}

void AppController::sendFile(qint64 peerUin, const QString& path,
                             const QString& clientMsgId)
{
    ChatWindow* chat = chatFor(peerUin);
    if (!chat) {
        return;
    }

    const QFileInfo info(path);
    ChatMessage local;
    local.clientMsgId = clientMsgId;
    local.fromUin = m_selfUin;
    local.toUin = peerUin;
    local.isFile = true;
    local.sentAt = nowMs();
    local.file.filename = info.fileName();
    local.file.size = info.size();
    local.file.mime = QStringLiteral("application/octet-stream");
    local.file.status = QStringLiteral("uploading");
    chat->appendMessage(local);
    persistMessage(peerUin, local);

    transmitFile(peerUin, path, clientMsgId);
}

void AppController::transmitFile(qint64 peerUin, const QString& path,
                                 const QString& clientMsgId)
{
    if (!m_link.isConnected()) {
        m_outbox.enqueue(Outbox::Item{peerUin, clientMsgId, {}, path, true});
        if (ChatWindow* window = chatFor(peerUin)) {
            window->showBanner(QStringLiteral(
                "Нет связи: файл уйдёт после переподключения."));
        }
        return;
    }

    if (!m_transfers->sendFile(peerUin, path, clientMsgId)) {
        if (ChatWindow* window = chatFor(peerUin)) {
            window->showBanner(
                QStringLiteral("Не удалось отправить файл %1").arg(path),
                true);
        }
    }
}

qint64 AppController::peerOfTransfer(qint64 transferId) const
{
    return m_transferPeer.value(transferId, 0);
}

ChatWindow* AppController::chatOfTransfer(qint64 transferId) const
{
    const qint64 peerUin = peerOfTransfer(transferId);
    if (peerUin <= 0) {
        return nullptr;
    }
    return chatFor(peerUin);
}

void AppController::applyFileEvent(qint64 transferId, const QString& status)
{
    if (ChatWindow* chat = chatOfTransfer(transferId)) {
        chat->model()->setFileStatus(transferId, status);
        persistFileStatus(chat->peerUin(), transferId, status);
    }
}

void AppController::persistMessage(qint64 peerUin, const ChatMessage& message)
{
    if (m_store && m_store->isOpen() && peerUin > 0) {
        m_store->saveMessage(peerUin, message);
    }
}

void AppController::persistFileStatus(qint64 peerUin, qint64 transferId,
                                      const QString& status,
                                      const QString& localPath)
{
    if (m_store && m_store->isOpen() && peerUin > 0 && transferId > 0) {
        m_store->updateFileStatus(peerUin, transferId, status, localPath);
    }
}

void AppController::onEvent(const QString& event, const QJsonObject& payload)
{
    if (event == QLatin1String("presence.update")) {
        const qint64 uin = idValue(payload.value(QStringLiteral("uin")));
        const QString status =
            payload.value(QStringLiteral("status")).toString();
        const qint64 lastSeen =
            idValue(payload.value(QStringLiteral("last_seen")));

        for (Contact& contact : m_contacts) {
            if (contact.uin == uin) {
                contact.status = status;
                if (lastSeen > 0) {
                    contact.lastSeen = lastSeen;
                }
                break;
            }
        }
        if (m_main) {
            m_main->contacts()->updateStatus(uin, status, lastSeen);
        }
        if (ChatWindow* chat = chatFor(uin)) {
            chat->setPeerStatus(status);
        }
        return;
    }

    if (event == QLatin1String("message.new")) {
        const QJsonObject message =
            payload.value(QStringLiteral("message")).toObject();
        handleIncomingMessage(message);
        return;
    }

    if (event == QLatin1String("message.delivered")) {
        const qint64 peerUin =
            idValue(payload.value(QStringLiteral("peer_uin")));
        ChatWindow* chat = chatFor(peerUin);
        if (!chat) {
            return;
        }
        const QJsonArray items =
            payload.value(QStringLiteral("items")).toArray();
        for (const QJsonValue& value : items) {
            const qint64 serverId = idValue(
                value.toObject().value(QStringLiteral("server_id")));
            chat->model()->setDelivered(serverId);
            if (m_store) {
                m_store->markDelivered(peerUin, serverId);
            }
        }
        return;
    }

    if (event == QLatin1String("message.read")) {
        const qint64 peerUin =
            idValue(payload.value(QStringLiteral("peer_uin")));
        const qint64 upTo = idValue(
            payload.value(QStringLiteral("up_to_server_id")));
        if (ChatWindow* chat = chatFor(peerUin)) {
            chat->model()->markRead(upTo);
        }
        if (m_store) {
            m_store->markRead(peerUin, upTo);
        }
        return;
    }

    if (event == QLatin1String("file.stored")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("stored"));
        return;
    }
    if (event == QLatin1String("file.accepted")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("accepted"));
        return;
    }
    if (event == QLatin1String("file.completed")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("completed"));
        return;
    }
    if (event == QLatin1String("file.rejected")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("rejected"));
        return;
    }
    if (event == QLatin1String("file.cancelled")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("cancelled"));
        return;
    }
    if (event == QLatin1String("file.expired")) {
        applyFileEvent(idValue(payload.value(QStringLiteral("transfer_id"))),
                       QStringLiteral("expired"));
        return;
    }
    if (event == QLatin1String("file.failed")) {
        const qint64 transferId =
            idValue(payload.value(QStringLiteral("transfer_id")));
        applyFileEvent(transferId, QStringLiteral("failed"));
        if (ChatWindow* chat = chatOfTransfer(transferId)) {
            chat->model()->setFileError(
                transferId,
                payload.value(QStringLiteral("message")).toString());
        }
        return;
    }

    if (event == QLatin1String("session.replaced")) {
        m_loggingOut = true;
        m_reconnectTimer->stop();
        m_outbox.clear();
        resetSession();
        showLogin();
        if (m_login) {
            m_login->showError(QStringLiteral(
                "Сессия открыта в другом месте. Войдите заново."));
        }
        return;
    }
}

void AppController::onDisconnected(const QString& reason)
{
    m_online = false;

    if (m_loggingOut) {
        if (m_login) {
            m_login->setBusy(false);
        }
        return;
    }

    if (!m_main) {
        // Обрыв во время первой попытки входа.
        if (m_login) {
            m_login->setBusy(false);
            m_login->showError(
                QStringLiteral("Соединение потеряно: %1").arg(reason));
        }
        return;
    }

    m_main->setConnectionState(QStringLiteral("соединение потеряно"), false);
    m_main->showBanner(
        QStringLiteral("Соединение потеряно: %1").arg(reason), true);
    scheduleReconnect();
}

void AppController::scheduleReconnect()
{
    if (m_loggingOut || m_host.isEmpty() || m_port == 0 || m_online) {
        return;
    }

    ++m_reconnectAttempts;
    const int exponent = std::min(4, m_reconnectAttempts - 1);
    const int delayMs = std::min(15'000, 1'000 << exponent);

    if (m_main) {
        m_main->showBanner(
            QStringLiteral("Переподключение через %1 с…")
                .arg(delayMs / 1000));
    }
    m_reconnectTimer->start(delayMs);
}

void AppController::reconnectNow()
{
    if (m_loggingOut || m_online) {
        return;
    }

    m_reconnecting = true;
    if (m_main) {
        m_main->setConnectionState(QStringLiteral("переподключение…"), false);
    }

    beginConnection(m_host, m_port, [this]() {
        doLogin(m_selfUin, m_password, true);
    });
}

void AppController::flushOutbox()
{
    if (m_outbox.isEmpty()) {
        return;
    }

    const QList<Outbox::Item> items = m_outbox.takeAll();
    for (const Outbox::Item& item : items) {
        if (item.isFile) {
            transmitFile(item.peerUin, item.filePath, item.clientMsgId);
        } else {
            transmitText(item.peerUin, item.body, item.clientMsgId);
        }
    }
}

void AppController::resetSession()
{
    m_online = false;
    if (m_store) {
        m_store->close();
        m_store.reset();
    }
    m_storeUin = 0;
    m_selfUin = 0;
    m_nickname.clear();
    m_contacts.clear();
    m_transferPeer.clear();
    m_readCursor.clear();

    const QList<ChatWindow*> chats = m_chats.values();
    m_chats.clear();
    for (ChatWindow* chat : chats) {
        chat->disconnect(this);
        chat->close();
        chat->deleteLater();
    }

    if (m_main) {
        m_main->disconnect(this);
        m_main->close();
        m_main->deleteLater();
        m_main = nullptr;
    }
}

void AppController::reportError(const QString& message)
{
    if (m_main) {
        m_main->showBanner(message, true);
    } else if (m_login) {
        m_login->showError(message);
    }
}

} // namespace icq::client
