#include "icq/server/dispatcher.h"

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/client_connection.h"
#include "icq/server/contact_service.h"
#include "icq/server/file_service.h"
#include "icq/server/message_service.h"
#include "icq/server/presence_service.h"
#include "icq/server/user_repository.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonValue>

#include <cmath>
#include <exception>
#include <optional>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

bool isPreAuthMethod(const QString& method)
{
    return method == QLatin1String("auth.register")
        || method == QLatin1String("auth.login")
        || method == QLatin1String("system.ping");
}

std::optional<qint64> parseUin(const QJsonObject& payload,
                               const QString& key = QStringLiteral("uin"))
{
    const QJsonValue value = payload.value(key);
    if (!value.isDouble()) {
        return std::nullopt;
    }

    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 100'000.0 || number > 999'999'999.0
        || std::floor(number) != number) {
        return std::nullopt;
    }
    return static_cast<qint64>(number);
}

std::optional<qint64> parseOptionalId(const QJsonObject& payload,
                                      const QString& key)
{
    const QJsonValue value = payload.value(key);
    if (value.isUndefined() || value.isNull()) {
        return std::nullopt;
    }
    if (!value.isDouble()) {
        return std::nullopt;
    }

    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 0 || std::floor(number) != number) {
        return std::nullopt;
    }
    return static_cast<qint64>(number);
}

std::optional<qint64> parsePositiveId(const QJsonObject& payload,
                                      const QString& key)
{
    const auto value = parseOptionalId(payload, key);
    if (!value || *value <= 0) {
        return std::nullopt;
    }
    return value;
}

} // namespace

Dispatcher::Dispatcher(AuthService& auth, UserRepository& users,
                       ContactService& contacts, PresenceService& presence,
                       MessageService& messages, FileService& files,
                       QObject* parent)
    : QObject(parent)
    , m_auth(auth)
    , m_users(users)
    , m_contacts(contacts)
    , m_presence(presence)
    , m_messages(messages)
    , m_files(files)
{
}

void Dispatcher::dispatch(ClientConnection* connection,
                          const QJsonObject& frame)
{
    const auto requestId = envelopeId(frame);
    if (!requestId) {
        qWarning().noquote()
            << "request without id from" << connection->peerAddress();
        connection->abort();
        return;
    }

    const quint64 id = *requestId;

    if (frame.value(QStringLiteral("v")).toInt(-1)
        != icq::limits::kProtocolVersion) {
        connection->sendError(id, ErrorCode::UnsupportedVersion,
                              QStringLiteral("unsupported protocol version"));
        connection->closeAfterFlush();
        return;
    }

    if (!isRequest(frame)) {
        connection->sendError(id, ErrorCode::BadRequest,
                              QStringLiteral("expected a request envelope"));
        return;
    }

    const QString method = envelopeMethod(frame);
    if (method.isEmpty()) {
        connection->sendError(id, ErrorCode::BadRequest,
                              QStringLiteral("method is required"));
        return;
    }

    const QJsonObject payload = envelopePayload(frame);
    const bool authenticated = connection->isAuthenticated();

    if (!authenticated && !isPreAuthMethod(method)) {
        connection->sendError(id, ErrorCode::AuthRequired,
                              QStringLiteral("authentication required"));
        return;
    }

    if (authenticated
        && (method == QLatin1String("auth.login")
            || method == QLatin1String("auth.register"))) {
        connection->sendError(id, ErrorCode::AlreadyAuthenticated,
                              QStringLiteral("already authenticated"));
        return;
    }

    try {
        handleRequest(connection, id, method, payload);
    } catch (const std::exception& exception) {
        qWarning().noquote()
            << "exception while handling" << method << ":"
            << exception.what();
        connection->sendError(id, ErrorCode::Internal,
                              QStringLiteral("internal server error"));
    } catch (...) {
        qWarning().noquote()
            << "unknown exception while handling" << method;
        connection->sendError(id, ErrorCode::Internal,
                              QStringLiteral("internal server error"));
    }
}

void Dispatcher::handleRequest(ClientConnection* connection, quint64 id,
                               const QString& method,
                               const QJsonObject& payload)
{
    if (method == QLatin1String("system.ping")) {
        QJsonObject response;
        response.insert(QStringLiteral("ts"), payload.value(QStringLiteral("ts")));
        response.insert(QStringLiteral("server_time"),
                        static_cast<double>(nowMs()));
        connection->sendResponse(id, response);
        return;
    }

    if (method == QLatin1String("auth.register")) {
        const QString nickname =
            payload.value(QStringLiteral("nickname")).toString();
        const QString password =
            payload.value(QStringLiteral("password")).toString();

        const AuthResult result = m_auth.registerUser(nickname, password);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }

        qInfo().noquote()
            << "registered uin" << result.payload.value(QStringLiteral("uin"))
            << "from" << connection->peerAddress();
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("auth.login")) {
        const double uinNumber =
            payload.value(QStringLiteral("uin")).toDouble(0.0);
        const QString password =
            payload.value(QStringLiteral("password")).toString();

        if (uinNumber < 100'000.0 || uinNumber > 999'999'999.0) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const AuthResult result = m_auth.login(
            static_cast<qint64>(uinNumber), password, connection);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }

        if (result.replaced) {
            result.replaced->sendEvent(
                QStringLiteral("session.replaced"),
                QJsonObject{{QStringLiteral("reason"),
                             QStringLiteral("new_login")}});
            result.replaced->closeAfterFlush();
        }

        connection->bindSession(result.userId, result.uin,
                                QStringLiteral("online"));
        qInfo().noquote()
            << "login uin" << result.uin << "from"
            << connection->peerAddress();
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("auth.logout")) {
        if (!connection->isAuthenticated()) {
            connection->sendError(id, ErrorCode::AuthRequired,
                                  QStringLiteral("authentication required"));
            return;
        }

        m_auth.logout(connection->userId(), connection);
        connection->clearSession();
        connection->sendResponse(id);
        connection->closeAfterFlush();
        return;
    }

    if (method == QLatin1String("users.lookup")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const auto user = m_users.byUin(*uin);
        if (!user) {
            connection->sendError(id, ErrorCode::UserNotFound,
                                  QStringLiteral("user not found"));
            return;
        }

        const qint64 ownerId = connection->userId();
        const bool isContact = m_contacts.isContact(ownerId, user->id);
        const QString status =
            isContact ? m_contacts.visibleStatus(ownerId, user->id)
                      : QStringLiteral("offline");

        QJsonObject result;
        result.insert(QStringLiteral("uin"),
                      static_cast<double>(user->uin));
        result.insert(QStringLiteral("nickname"), user->nickname);
        result.insert(QStringLiteral("status"), status);
        if (isContact && status == QLatin1String("offline")
            && user->lastSeen) {
            result.insert(QStringLiteral("last_seen"),
                          static_cast<double>(*user->lastSeen));
        } else {
            result.insert(QStringLiteral("last_seen"), QJsonValue::Null);
        }
        connection->sendResponse(id, result);
        return;
    }

    if (method == QLatin1String("presence.set_status")) {
        const ServiceResult result = m_presence.setStatus(
            connection->userId(),
            payload.value(QStringLiteral("status")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("contacts.get")) {
        connection->sendResponse(
            id, QJsonObject{{QStringLiteral("contacts"),
                             m_contacts.list(connection->userId())}});
        return;
    }

    if (method == QLatin1String("contacts.add")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const ServiceResult result = m_contacts.add(
            connection->userId(), *uin,
            payload.value(QStringLiteral("alias")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("contacts.remove")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const ServiceResult result =
            m_contacts.remove(connection->userId(), *uin);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("contacts.rename")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const ServiceResult result = m_contacts.rename(
            connection->userId(), *uin,
            payload.value(QStringLiteral("alias")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("contacts.block")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const ServiceResult result =
            m_contacts.block(connection->userId(), *uin);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("contacts.unblock")) {
        const auto uin = parseUin(payload);
        if (!uin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid UIN"));
            return;
        }

        const ServiceResult result =
            m_contacts.unblock(connection->userId(), *uin);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("messages.send")) {
        const auto toUin = parseUin(payload, QStringLiteral("to_uin"));
        if (!toUin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid to_uin"));
            return;
        }

        const ServiceResult result = m_messages.send(
            connection->userId(), *toUin,
            payload.value(QStringLiteral("client_msg_id")).toString(),
            payload.value(QStringLiteral("body")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("messages.offline")) {
        const ServiceResult result = m_messages.offline(
            connection->userId(),
            parseOptionalId(payload, QStringLiteral("after_id")),
            payload.value(QStringLiteral("limit")).toInt(0));
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("messages.history")) {
        const auto peerUin = parseUin(payload, QStringLiteral("peer_uin"));
        if (!peerUin) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid peer_uin"));
            return;
        }

        const ServiceResult result = m_messages.history(
            connection->userId(), *peerUin,
            parseOptionalId(payload, QStringLiteral("before_id")),
            payload.value(QStringLiteral("limit")).toInt(0));
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("messages.delivered")) {
        const QJsonValue idsValue = payload.value(QStringLiteral("server_ids"));
        if (!idsValue.isArray()) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("server_ids must be an array"));
            return;
        }

        QList<qint64> serverIds;
        const QJsonArray ids = idsValue.toArray();
        for (const QJsonValue& value : ids) {
            const auto serverId = parseOptionalId(
                QJsonObject{{QStringLiteral("id"), value}},
                QStringLiteral("id"));
            if (!serverId) {
                connection->sendError(
                    id, ErrorCode::ValidationFailed,
                    QStringLiteral("server_ids must contain integers"));
                return;
            }
            serverIds.append(*serverId);
        }

        const ServiceResult result =
            m_messages.delivered(connection->userId(), serverIds);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("messages.read")) {
        const auto peerUin = parseUin(payload, QStringLiteral("peer_uin"));
        const auto upTo = parseOptionalId(
            payload, QStringLiteral("up_to_server_id"));
        if (!peerUin || !upTo) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid read cursor"));
            return;
        }

        const ServiceResult result =
            m_messages.read(connection->userId(), *peerUin, *upTo);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.offer")) {
        const auto toUin = parseUin(payload, QStringLiteral("to_uin"));
        const auto size = parseOptionalId(payload, QStringLiteral("size"));
        if (!toUin || !size) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid to_uin or size"));
            return;
        }

        const ServiceResult result = m_files.offer(
            connection->userId(), *toUin,
            payload.value(QStringLiteral("client_msg_id")).toString(),
            payload.value(QStringLiteral("filename")).toString(), *size,
            payload.value(QStringLiteral("mime")).toString(),
            payload.value(QStringLiteral("sha256")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.upload_chunk")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        const auto offset = parseOptionalId(
            payload, QStringLiteral("offset"));
        if (!transferId || !offset) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id or offset"));
            return;
        }

        const QString encoded =
            payload.value(QStringLiteral("data")).toString();
        const QByteArray data =
            QByteArray::fromBase64(encoded.toLatin1());
        if (data.isEmpty() && !encoded.isEmpty()) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("data must be base64"));
            return;
        }

        const ServiceResult result = m_files.uploadChunk(
            connection->userId(), *transferId, *offset, data);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.upload_complete")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result = m_files.uploadComplete(
            connection->userId(), *transferId,
            payload.value(QStringLiteral("sha256")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.accept")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result =
            m_files.accept(connection->userId(), *transferId);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.download_chunk")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        const auto offset = parseOptionalId(
            payload, QStringLiteral("offset"));
        const auto maxLen = parsePositiveId(
            payload, QStringLiteral("max_len"));
        if (!transferId || !offset || !maxLen
            || *maxLen > icq::limits::kFileChunkSize) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid download cursor"));
            return;
        }

        const ServiceResult result = m_files.downloadChunk(
            connection->userId(), *transferId, *offset,
            static_cast<int>(*maxLen));
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.download_complete")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result = m_files.downloadComplete(
            connection->userId(), *transferId,
            payload.value(QStringLiteral("sha256")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.reject")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result = m_files.reject(
            connection->userId(), *transferId,
            payload.value(QStringLiteral("reason")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.cancel")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result = m_files.cancel(
            connection->userId(), *transferId,
            payload.value(QStringLiteral("reason")).toString());
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    if (method == QLatin1String("files.status")) {
        const auto transferId = parsePositiveId(
            payload, QStringLiteral("transfer_id"));
        if (!transferId) {
            connection->sendError(id, ErrorCode::ValidationFailed,
                                  QStringLiteral("invalid transfer_id"));
            return;
        }

        const ServiceResult result =
            m_files.status(connection->userId(), *transferId);
        if (!result.ok) {
            connection->sendError(id, result.code, result.message);
            return;
        }
        connection->sendResponse(id, result.payload);
        return;
    }

    connection->sendError(id, ErrorCode::MethodNotFound,
                          QStringLiteral("unknown method: %1").arg(method));
}

} // namespace icq::server
