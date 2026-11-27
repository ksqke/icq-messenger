#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <memory>
#include <functional>

#include "icq/client/client_link.h"
#include "icq/client/local_store.h"
#include "icq/client/outbox.h"
#include "icq/client/types.h"

namespace icq::client {

class ChatWindow;
class LoginDialog;
class MainWindow;
class TransferManager;

// Связывает окна, транспорт и файловые передачи.
class AppController : public QObject
{
    Q_OBJECT

public:
    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;

    void start();

private slots:
    void onLoginRequested(const QString& host, quint16 port, qint64 uin,
                          const QString& password);
    void onRegisterRequested(const QString& host, quint16 port,
                             const QString& nickname, const QString& password);
    void onConnected();
    void onDisconnected(const QString& reason);
    void onEvent(const QString& event, const QJsonObject& payload);

private:
    void beginConnection(const QString& host, quint16 port,
                         std::function<void()> onReady);
    void doLogin(qint64 uin, const QString& password, bool reconnecting);
    void doRegister(const QString& nickname, const QString& password);

    void scheduleReconnect();
    void reconnectNow();
    void flushOutbox();
    void transmitText(qint64 peerUin, const QString& body,
                      const QString& clientMsgId);
    void transmitFile(qint64 peerUin, const QString& path,
                      const QString& clientMsgId);

    void enterSession(const QJsonObject& loginPayload);
    void loadContacts();
    void loadOfflineMessages(qint64 afterId = 0);
    void sendDelivered(const QList<qint64>& serverIds);

    ChatWindow* chatFor(qint64 peerUin) const;
    ChatWindow* openChat(qint64 peerUin, const QString& title,
                         bool loadHistory = true);
    void handleIncomingMessage(const QJsonObject& json);
    void sendText(qint64 peerUin, const QString& body,
                  const QString& clientMsgId);
    void sendFile(qint64 peerUin, const QString& path,
                  const QString& clientMsgId);
    void sendFileToServer(qint64 peerUin, const QString& path,
                          const QString& clientMsgId);

    void applyFileEvent(qint64 transferId, const QString& status);
    void persistMessage(qint64 peerUin, const ChatMessage& message);
    void persistFileStatus(qint64 peerUin, qint64 transferId,
                           const QString& status,
                           const QString& localPath = {});
    qint64 peerOfTransfer(qint64 transferId) const;
    ChatWindow* chatOfTransfer(qint64 transferId) const;

    void resetSession();
    void showLogin();
    void reportError(const QString& message);

    ClientLink m_link;
    std::unique_ptr<TransferManager> m_transfers;
    LoginDialog* m_login = nullptr;
    MainWindow* m_main = nullptr;
    std::unique_ptr<LocalStore> m_store;
    qint64 m_storeUin = 0;
    QHash<qint64, ChatWindow*> m_chats;
    QHash<qint64, qint64> m_transferPeer;
    QHash<qint64, qint64> m_readCursor;
    QList<Contact> m_contacts;

    qint64 m_selfUin = 0;
    QString m_nickname;
    bool m_online = false;
    std::function<void()> m_onConnected;

    QString m_host;
    quint16 m_port = 0;
    QString m_password;
    Outbox m_outbox;
    QTimer* m_reconnectTimer = nullptr;
    int m_reconnectAttempts = 0;
    bool m_loggingOut = false;
    bool m_reconnecting = false;
};

} // namespace icq::client
