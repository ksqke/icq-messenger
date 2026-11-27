#include "icq/server/presence_service.h"

#include "icq/server/client_connection.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

#include <QDateTime>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

bool isValidStatus(const QString& status)
{
    return status == QLatin1String("online")
        || status == QLatin1String("away")
        || status == QLatin1String("dnd")
        || status == QLatin1String("invisible");
}

} // namespace

PresenceService::PresenceService(SessionManager& sessions, Database& db,
                                 ContactService& contacts,
                                 UserRepository& users)
    : m_sessions(sessions)
    , m_db(db)
    , m_contacts(contacts)
    , m_users(users)
{
}

ServiceResult PresenceService::setStatus(qint64 userId, const QString& status)
{
    if (!isValidStatus(status)) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("status must be online, away, dnd or invisible"));
    }

    Session* session = m_sessions.find(userId);
    if (!session) {
        return ServiceResult::failure(ErrorCode::AuthRequired,
                                      QStringLiteral("authentication required"));
    }

    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE users SET last_status = ?, last_seen = ? WHERE id = ?"));
    update.addBindValue(status);
    update.addBindValue(nowMs());
    update.addBindValue(userId);
    if (!update.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot update presence: %1")
                .arg(update.lastError().text()));
    }

    session->status = status;
    notifyStatus(userId);
    return ServiceResult::success();
}

QJsonObject PresenceService::payloadFor(qint64 userId,
                                        const QString& status) const
{
    QJsonObject payload;
    const auto user = m_users.byId(userId);
    if (!user) {
        return payload;
    }

    payload.insert(QStringLiteral("uin"), static_cast<double>(user->uin));
    payload.insert(QStringLiteral("status"), status);

    if (status == QLatin1String("offline")) {
        if (user->lastSeen) {
            payload.insert(QStringLiteral("last_seen"),
                           static_cast<double>(*user->lastSeen));
        } else {
            payload.insert(QStringLiteral("last_seen"), QJsonValue::Null);
        }
    } else {
        payload.insert(QStringLiteral("last_seen"), QJsonValue::Null);
    }

    return payload;
}

void PresenceService::notifyStatus(qint64 userId)
{
    const auto user = m_users.byId(userId);
    if (!user) {
        return;
    }

    QString status = QStringLiteral("offline");
    if (const Session* session = m_sessions.find(userId)) {
        status = session->status;
    }
    if (status == QLatin1String("invisible")) {
        status = QStringLiteral("offline");
    }

    const QJsonObject payload = payloadFor(userId, status);
    if (payload.isEmpty()) {
        return;
    }

    const QList<qint64> owners = m_contacts.ownersOf(userId);
    for (qint64 ownerId : owners) {
        if (m_contacts.isBlocked(ownerId, userId)) {
            continue;
        }

        const Session* owner = m_sessions.find(ownerId);
        if (owner && owner->connection) {
            owner->connection->sendEvent(QStringLiteral("presence.update"),
                                         payload);
        }
    }
}

} // namespace icq::server
