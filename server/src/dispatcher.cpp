#include "icq/server/dispatcher.h"

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/client_connection.h"
#include "icq/server/session_manager.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonValue>

#include <exception>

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

} // namespace

Dispatcher::Dispatcher(Database& db, AuthService& auth,
                       SessionManager& sessions, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_auth(auth)
    , m_sessions(sessions)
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

    connection->sendError(id, ErrorCode::MethodNotFound,
                          QStringLiteral("unknown method: %1").arg(method));
}

} // namespace icq::server
