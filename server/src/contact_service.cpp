#include "icq/server/contact_service.h"

#include "icq/limits.h"
#include "icq/server/database.h"
#include "icq/server/session_manager.h"

#include <QDateTime>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString normalizedAlias(const QString& alias, bool* valid)
{
    const QString trimmed = alias.trimmed();
    if (trimmed.size() > icq::limits::kMaxNicknameLength) {
        *valid = false;
        return {};
    }
    *valid = true;
    return trimmed;
}

QJsonValue lastSeenValue(const UserRecord& user)
{
    if (!user.lastSeen) {
        return QJsonValue::Null;
    }
    return QJsonValue(static_cast<double>(*user.lastSeen));
}

} // namespace

ContactService::ContactService(Database& db, SessionManager& sessions,
                               UserRepository& users)
    : m_db(db)
    , m_sessions(sessions)
    , m_users(users)
{
}

ServiceResult ContactService::add(qint64 ownerId, qint64 contactUin,
                                  const QString& alias)
{
    const auto contact = m_users.byUin(contactUin);
    if (!contact) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (contact->id == ownerId) {
        return ServiceResult::failure(ErrorCode::CannotAddSelf,
                                      QStringLiteral("cannot add yourself"));
    }

    bool aliasValid = false;
    const QString cleanAlias = normalizedAlias(alias, &aliasValid);
    if (!aliasValid) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("alias must be at most %1 characters")
                .arg(icq::limits::kMaxNicknameLength));
    }

    if (isContact(ownerId, contact->id)) {
        return ServiceResult::failure(ErrorCode::ContactExists,
                                      QStringLiteral("contact already exists"));
    }

    const qint64 now = nowMs();
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "INSERT INTO contacts (owner_id, contact_id, alias, added_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?)"));
    query.addBindValue(ownerId);
    query.addBindValue(contact->id);
    query.addBindValue(cleanAlias.isEmpty() ? QVariant() : QVariant(cleanAlias));
    query.addBindValue(now);
    query.addBindValue(now);

    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot add contact: %1").arg(query.lastError().text()));
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("contact"), buildContact(ownerId, *contact)}});
}

ServiceResult ContactService::remove(qint64 ownerId, qint64 contactUin)
{
    const auto contact = m_users.byUin(contactUin);
    if (!contact) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (!isContact(ownerId, contact->id)) {
        return ServiceResult::failure(ErrorCode::ContactNotFound,
                                      QStringLiteral("contact not found"));
    }

    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "DELETE FROM contacts WHERE owner_id = ? AND contact_id = ?"));
    query.addBindValue(ownerId);
    query.addBindValue(contact->id);
    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot remove contact: %1")
                .arg(query.lastError().text()));
    }

    return ServiceResult::success();
}

ServiceResult ContactService::rename(qint64 ownerId, qint64 contactUin,
                                     const QString& alias)
{
    const auto contact = m_users.byUin(contactUin);
    if (!contact) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (!isContact(ownerId, contact->id)) {
        return ServiceResult::failure(ErrorCode::ContactNotFound,
                                      QStringLiteral("contact not found"));
    }

    bool aliasValid = false;
    const QString cleanAlias = normalizedAlias(alias, &aliasValid);
    if (!aliasValid) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("alias must be at most %1 characters")
                .arg(icq::limits::kMaxNicknameLength));
    }

    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "UPDATE contacts SET alias = ?, updated_at = ? "
        "WHERE owner_id = ? AND contact_id = ?"));
    query.addBindValue(cleanAlias.isEmpty() ? QVariant() : QVariant(cleanAlias));
    query.addBindValue(nowMs());
    query.addBindValue(ownerId);
    query.addBindValue(contact->id);
    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot rename contact: %1")
                .arg(query.lastError().text()));
    }

    return ServiceResult::success();
}

ServiceResult ContactService::block(qint64 ownerId, qint64 targetUin)
{
    const auto target = m_users.byUin(targetUin);
    if (!target) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (target->id == ownerId) {
        return ServiceResult::failure(ErrorCode::ValidationFailed,
                                      QStringLiteral("cannot block yourself"));
    }

    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO blocks (owner_id, blocked_id, created_at) "
        "VALUES (?, ?, ?)"));
    query.addBindValue(ownerId);
    query.addBindValue(target->id);
    query.addBindValue(nowMs());
    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot block user: %1")
                .arg(query.lastError().text()));
    }

    return ServiceResult::success();
}

ServiceResult ContactService::unblock(qint64 ownerId, qint64 targetUin)
{
    const auto target = m_users.byUin(targetUin);
    if (!target) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }

    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "DELETE FROM blocks WHERE owner_id = ? AND blocked_id = ?"));
    query.addBindValue(ownerId);
    query.addBindValue(target->id);
    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot unblock user: %1")
                .arg(query.lastError().text()));
    }

    return ServiceResult::success();
}

QJsonArray ContactService::list(qint64 ownerId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT u.id, u.uin, u.nickname, c.alias, u.last_seen, "
        "       CASE WHEN b1.owner_id IS NULL THEN 0 ELSE 1 END, "
        "       CASE WHEN b2.owner_id IS NULL THEN 0 ELSE 1 END "
        "FROM contacts c "
        "JOIN users u ON u.id = c.contact_id "
        "LEFT JOIN blocks b1 "
        "  ON b1.owner_id = c.owner_id AND b1.blocked_id = c.contact_id "
        "LEFT JOIN blocks b2 "
        "  ON b2.owner_id = c.contact_id AND b2.blocked_id = c.owner_id "
        "WHERE c.owner_id = ? "
        "ORDER BY u.nickname COLLATE NOCASE"));

    QJsonArray array;
    query.addBindValue(ownerId);
    if (!query.exec()) {
        return array;
    }

    while (query.next()) {
        const qint64 contactId = query.value(0).toLongLong();
        const bool blockedByMe = query.value(5).toInt() != 0;
        const bool blockedMe = query.value(6).toInt() != 0;
        const bool blocked = blockedByMe || blockedMe;

        UserRecord contact;
        contact.id = contactId;
        contact.uin = query.value(1).toLongLong();
        contact.nickname = query.value(2).toString();
        if (!query.value(4).isNull()) {
            contact.lastSeen = query.value(4).toLongLong();
        }

        QJsonObject object;
        object.insert(QStringLiteral("uin"),
                      static_cast<double>(contact.uin));
        object.insert(QStringLiteral("nickname"), contact.nickname);

        const QString alias = query.value(3).toString();
        object.insert(QStringLiteral("alias"),
                      alias.isEmpty() ? QJsonValue(QJsonValue::Null)
                                      : QJsonValue(alias));
        object.insert(QStringLiteral("status"),
                      statusOfContact(ownerId, contactId, blocked));
        object.insert(QStringLiteral("last_seen"),
                      blocked ? QJsonValue(QJsonValue::Null)
                              : lastSeenValue(contact));
        object.insert(QStringLiteral("is_blocked"), blockedByMe);
        array.append(object);
    }

    return array;
}

QJsonObject ContactService::buildContact(qint64 ownerId,
                                         const UserRecord& contact) const
{
    const bool blocked = isBlocked(ownerId, contact.id);

    QJsonObject object;
    object.insert(QStringLiteral("uin"), static_cast<double>(contact.uin));
    object.insert(QStringLiteral("nickname"), contact.nickname);

    const QString alias = aliasOf(ownerId, contact.id);
    object.insert(QStringLiteral("alias"),
                  alias.isEmpty() ? QJsonValue(QJsonValue::Null)
                                  : QJsonValue(alias));
    object.insert(QStringLiteral("status"),
                  statusOfContact(ownerId, contact.id, blocked));
    object.insert(QStringLiteral("last_seen"),
                  blocked ? QJsonValue(QJsonValue::Null)
                          : lastSeenValue(contact));
    object.insert(QStringLiteral("is_blocked"),
                  isBlocked(ownerId, contact.id));
    return object;
}

bool ContactService::isContact(qint64 ownerId, qint64 contactId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT 1 FROM contacts WHERE owner_id = ? AND contact_id = ?"));
    query.addBindValue(ownerId);
    query.addBindValue(contactId);
    return query.exec() && query.next();
}

bool ContactService::isBlocked(qint64 a, qint64 b) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT 1 FROM blocks "
        "WHERE (owner_id = ? AND blocked_id = ?) "
        "   OR (owner_id = ? AND blocked_id = ?) LIMIT 1"));
    query.addBindValue(a);
    query.addBindValue(b);
    query.addBindValue(b);
    query.addBindValue(a);
    return query.exec() && query.next();
}

QList<qint64> ContactService::ownersOf(qint64 contactId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT owner_id FROM contacts WHERE contact_id = ?"));
    query.addBindValue(contactId);

    QList<qint64> owners;
    if (!query.exec()) {
        return owners;
    }
    while (query.next()) {
        owners.append(query.value(0).toLongLong());
    }
    return owners;
}

QString ContactService::visibleStatus(qint64 ownerId, qint64 contactId) const
{
    return statusOfContact(ownerId, contactId, isBlocked(ownerId, contactId));
}

QString ContactService::aliasOf(qint64 ownerId, qint64 contactId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT alias FROM contacts WHERE owner_id = ? AND contact_id = ?"));
    query.addBindValue(ownerId);
    query.addBindValue(contactId);
    if (!query.exec() || !query.next()) {
        return {};
    }
    return query.value(0).toString();
}

QString ContactService::statusOfContact(qint64 ownerId, qint64 contactId,
                                        bool blocked) const
{
    if (blocked || ownerId == contactId) {
        return QStringLiteral("offline");
    }

    const Session* session = m_sessions.find(contactId);
    if (!session || session->status == QLatin1String("invisible")) {
        return QStringLiteral("offline");
    }
    return session->status;
}

} // namespace icq::server
