#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>

#include <functional>

#include "icq/protocol.h"

namespace icq::client {

// Результат запроса к серверу.
struct RpcReply {
    bool ok = false;
    QJsonObject payload;
    QString errorCode;
    QString errorMessage;
};

using RpcHandler = std::function<void(const RpcReply&)>;

// Транспорт клиента: TCP, кадры, сопоставление ответов с запросами.
class ClientLink : public QObject
{
    Q_OBJECT

public:
    explicit ClientLink(QObject* parent = nullptr);
    ~ClientLink() override;

    void connectToServer(const QString& host, quint16 port);
    void disconnectFromServer();

    bool isConnected() const;

    // Отправляет запрос. Обработчик вызывается ровно один раз.
    quint64 request(const QString& method, const QJsonObject& payload,
                    RpcHandler handler);

    void sendPing();

signals:
    void connected();
    void disconnected(const QString& reason);
    void eventReceived(const QString& event, const QJsonObject& payload);
    void transportError(const QString& message);

private slots:
    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketError();
    void onReadyRead();
    void onPingTimer();

private:
    struct Pending {
        QString method;
        RpcHandler handler;
        QTimer* timer = nullptr;
    };

    void failAll(const QString& reason);
    void deliver(quint64 id, const RpcReply& reply);

    QTcpSocket m_socket;
    ProtocolCodec m_codec;
    QHash<quint64, Pending> m_pending;
    QTimer m_pingTimer;
    quint64 m_nextId = 1;
    bool m_active = false;
};

} // namespace icq::client
