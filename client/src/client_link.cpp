#include "icq/client/client_link.h"

#include "icq/limits.h"

#include <QDebug>
#include <QJsonValue>

namespace icq::client {

namespace {

QString errorCodeOf(const QJsonObject& frame)
{
    return frame.value(QStringLiteral("error"))
        .toObject()
        .value(QStringLiteral("code"))
        .toString();
}

QString errorMessageOf(const QJsonObject& frame)
{
    return frame.value(QStringLiteral("error"))
        .toObject()
        .value(QStringLiteral("message"))
        .toString();
}

} // namespace

ClientLink::ClientLink(QObject* parent)
    : QObject(parent)
{
    connect(&m_socket, &QTcpSocket::connected,
            this, &ClientLink::onSocketConnected);
    connect(&m_socket, &QTcpSocket::disconnected,
            this, &ClientLink::onSocketDisconnected);
    connect(&m_socket, &QTcpSocket::errorOccurred,
            this, &ClientLink::onSocketError);
    connect(&m_socket, &QTcpSocket::readyRead,
            this, &ClientLink::onReadyRead);

    m_pingTimer.setInterval(icq::limits::kHeartbeatIntervalMs - 5'000);
    connect(&m_pingTimer, &QTimer::timeout, this, &ClientLink::onPingTimer);
}

ClientLink::~ClientLink()
{
    // Сокет должен замолчать раньше, чем разрушатся очереди запросов.
    m_socket.blockSignals(true);
    m_socket.abort();
    m_pingTimer.stop();
}

void ClientLink::connectToServer(const QString& host, quint16 port)
{
    m_socket.abort();
    m_codec.clear();
    m_active = true;
    m_socket.connectToHost(host, port);
}

void ClientLink::disconnectFromServer()
{
    m_active = false;
    m_pingTimer.stop();
    m_socket.disconnectFromHost();
}

bool ClientLink::isConnected() const
{
    return m_socket.state() == QAbstractSocket::ConnectedState;
}

quint64 ClientLink::request(const QString& method, const QJsonObject& payload,
                            RpcHandler handler)
{
    const quint64 id = m_nextId++;

    if (m_socket.state() != QAbstractSocket::ConnectedState) {
        RpcReply reply;
        reply.errorCode = QStringLiteral("NOT_CONNECTED");
        reply.errorMessage = QStringLiteral("нет соединения с сервером");
        if (handler) {
            handler(reply);
        }
        return id;
    }

    const auto encoded = ProtocolCodec::encode(makeRequest(id, method, payload));
    if (!encoded) {
        RpcReply reply;
        reply.errorCode = QStringLiteral("ENCODE_FAILED");
        reply.errorMessage = QStringLiteral("не удалось закодировать запрос");
        if (handler) {
            handler(reply);
        }
        return id;
    }

    Pending pending;
    pending.method = method;
    pending.handler = std::move(handler);

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(icq::limits::kRequestTimeoutMs);
    connect(timer, &QTimer::timeout, this, [this, id, method]() {
        const auto it = m_pending.find(id);
        if (it == m_pending.end()) {
            return;
        }
        RpcReply reply;
        reply.errorCode = QStringLiteral("TIMEOUT");
        reply.errorMessage =
            QStringLiteral("сервер не ответил на %1").arg(method);
        deliver(id, reply);
    });
    timer->start();
    pending.timer = timer;

    m_pending.insert(id, pending);
    m_socket.write(*encoded);
    m_socket.flush();
    return id;
}

void ClientLink::sendPing()
{
    if (!isConnected()) {
        return;
    }
    request(QStringLiteral("system.ping"),
            QJsonObject{{QStringLiteral("ts"), 0.0}}, nullptr);
}

void ClientLink::onSocketConnected()
{
    m_codec.clear();
    m_pingTimer.start();
    emit connected();
}

void ClientLink::onSocketDisconnected()
{
    m_pingTimer.stop();
    const bool wasActive = m_active;
    m_active = false;
    failAll(QStringLiteral("соединение закрыто"));
    if (wasActive) {
        emit disconnected(m_socket.errorString());
    }
}

void ClientLink::onSocketError()
{
    const QString message = m_socket.errorString();
    emit transportError(message);
    failAll(message);
}

void ClientLink::onReadyRead()
{
    m_codec.append(m_socket.readAll());

    for (;;) {
        const FrameResult result = m_codec.nextFrame();
        if (result.status == FrameResult::Status::NeedMoreData) {
            return;
        }
        if (result.status == FrameResult::Status::Error) {
            emit transportError(QStringLiteral("битый кадр: %1")
                                    .arg(result.error));
            m_socket.abort();
            return;
        }

        const QJsonObject frame = result.frame;

        if (isEvent(frame)) {
            const QString event = envelopeEvent(frame);
            const QJsonObject payload = envelopePayload(frame);
            if (event == QLatin1String("session.replaced")) {
                m_active = false;
                emit eventReceived(event, payload);
                m_socket.disconnectFromHost();
                continue;
            }
            emit eventReceived(event, payload);
            continue;
        }

        const auto id = envelopeId(frame);
        if (!id) {
            qWarning() << "response without id";
            continue;
        }

        RpcReply reply;
        reply.ok = frame.value(QStringLiteral("ok")).toBool();
        reply.payload = envelopePayload(frame);
        if (!reply.ok) {
            reply.errorCode = errorCodeOf(frame);
            reply.errorMessage = errorMessageOf(frame);
        }
        deliver(*id, reply);
    }
}

void ClientLink::onPingTimer()
{
    sendPing();
}

void ClientLink::deliver(quint64 id, const RpcReply& reply)
{
    const auto it = m_pending.find(id);
    if (it == m_pending.end()) {
        return;
    }

    const Pending pending = it.value();
    m_pending.erase(it);

    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    if (pending.handler) {
        pending.handler(reply);
    }
}

void ClientLink::failAll(const QString& reason)
{
    const QList<quint64> ids = m_pending.keys();
    for (quint64 id : ids) {
        RpcReply reply;
        reply.errorCode = QStringLiteral("DISCONNECTED");
        reply.errorMessage = reason;
        deliver(id, reply);
    }
}

} // namespace icq::client
