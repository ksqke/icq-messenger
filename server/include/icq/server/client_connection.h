#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSslError>
#include <QString>

#include "icq/protocol.h"

class QTcpSocket;

namespace icq::server {

class Dispatcher;

class ClientConnection : public QObject
{
    Q_OBJECT

public:
    ClientConnection(QTcpSocket* socket, Dispatcher* dispatcher,
                     bool tlsEnabled, QObject* parent = nullptr);
    ~ClientConnection() override;

    QTcpSocket* socket() const;

    bool isAuthenticated() const;
    qint64 userId() const;
    qint64 uin() const;
    QString status() const;

    void bindSession(qint64 userId, qint64 uin, const QString& status);
    void clearSession();

    void send(const QJsonObject& frame);
    void sendResponse(quint64 id, const QJsonObject& payload = {});
    void sendError(quint64 id, ErrorCode code, const QString& message);
    void sendEvent(const QString& event, const QJsonObject& payload = {});

    void closeAfterFlush();
    void abort();

    QString peerAddress() const;
    qint64 lastActivity() const;
    void touch();

signals:
    void disconnected(ClientConnection* connection);

private slots:
    void onReadyRead();
    void onDisconnected();
    void onEncrypted();
    void onSslErrors(const QList<QSslError>& errors);

private:
    void processBuffer();

    QTcpSocket* m_socket = nullptr;
    Dispatcher* m_dispatcher = nullptr;
    ProtocolCodec m_codec;
    bool m_tlsEnabled = false;
    bool m_secure = false;

    qint64 m_userId = 0;
    qint64 m_uin = 0;
    QString m_status;
    qint64 m_lastActivity = 0;
};

} // namespace icq::server
