#include "icq/server/message_service.h"

#include "icq/limits.h"
#include "icq/server/client_connection.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString messageSelect()
{
    return QStringLiteral(
        "SELECT m.id, su.uin, ru.uin, m.client_msg_id, m.body, m.msg_type, "
        "       m.sent_at, m.delivered_at, m.read_at, m.file_id, "
        "       f.filename, f.size, f.mime, f.sha256, f.status, "
        "       f.created_at, f.expires_at "
        "FROM messages m "
        "JOIN users su ON su.id = m.sender_id "
        "JOIN users ru ON ru.id = m.receiver_id "
        "LEFT JOIN file_transfers f ON f.id = m.file_id ");
}

QJsonValue timeValue(const QVariant& value)
{
    if (value.isNull()) {
        return QJsonValue::Null;
    }
    return QJsonValue(static_cast<double>(value.toLongLong()));
}

QJsonObject buildMessage(const QSqlQuery& query)
{
    QJsonObject message;
    message.insert(QStringLiteral("server_id"),
                   static_cast<double>(query.value(0).toLongLong()));
    message.insert(QStringLiteral("from_uin"),
                   static_cast<double>(query.value(1).toLongLong()));
    message.insert(QStringLiteral("to_uin"),
                   static_cast<double>(query.value(2).toLongLong()));
    message.insert(QStringLiteral("client_msg_id"), query.value(3).toString());
    message.insert(QStringLiteral("body"),
                   query.value(4).isNull()
                       ? QJsonValue(QJsonValue::Null)
                       : QJsonValue(query.value(4).toString()));
    message.insert(QStringLiteral("msg_type"), query.value(5).toString());
    message.insert(QStringLiteral("sent_at"), timeValue(query.value(6)));
    message.insert(QStringLiteral("delivered_at"), timeValue(query.value(7)));
    message.insert(QStringLiteral("read_at"), timeValue(query.value(8)));

    if (query.value(9).isNull()) {
        message.insert(QStringLiteral("file"), QJsonValue::Null);
    } else {
        QJsonObject file;
        file.insert(QStringLiteral("transfer_id"),
                    static_cast<double>(query.value(9).toLongLong()));
        file.insert(QStringLiteral("filename"), query.value(10).toString());
        file.insert(QStringLiteral("size"),
                    static_cast<double>(query.value(11).toLongLong()));
        file.insert(QStringLiteral("mime"),
                    query.value(12).isNull()
                        ? QJsonValue(QJsonValue::Null)
                        : QJsonValue(query.value(12).toString()));
        file.insert(QStringLiteral("sha256"), query.value(13).toString());
        file.insert(QStringLiteral("status"), query.value(14).toString());
        file.insert(QStringLiteral("created_at"), timeValue(query.value(15)));
        file.insert(QStringLiteral("expires_at"), timeValue(query.value(16)));
        message.insert(QStringLiteral("file"), file);
    }

    return message;
}

int clampLimit(int limit, int maximum)
{
    if (limit <= 0) {
        return maximum;
    }
    return std::clamp(limit, 1, maximum);
}

} // namespace

MessageService::MessageService(Database& db, SessionManager& sessions,
                               UserRepository& users, ContactService& contacts)
    : m_db(db)
    , m_sessions(sessions)
    , m_users(users)
    , m_contacts(contacts)
{
}

ServiceResult MessageService::send(qint64 senderId, qint64 toUin,
                                   const QString& clientMsgId,
                                   const QString& body)
{
    const auto recipient = m_users.byUin(toUin);
    if (!recipient) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (recipient->id == senderId) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("cannot send a message to yourself"));
    }

    const QString cleanClientId = clientMsgId.trimmed();
    if (cleanClientId.isEmpty() || cleanClientId.size() > 128) {
        return ServiceResult::failure(ErrorCode::ValidationFailed,
                                      QStringLiteral("invalid client_msg_id"));
    }
    if (body.isEmpty()) {
        return ServiceResult::failure(ErrorCode::ValidationFailed,
                                      QStringLiteral("body must not be empty"));
    }
    if (body.toUtf8().size() > icq::limits::kMaxBodyBytes) {
        return ServiceResult::failure(
            ErrorCode::MessageTooLarge,
            QStringLiteral("message body exceeds %1 bytes")
                .arg(icq::limits::kMaxBodyBytes));
    }
    if (m_contacts.isBlocked(senderId, recipient->id)) {
        return ServiceResult::failure(ErrorCode::Blocked,
                                      QStringLiteral("message blocked"));
    }

    // Идемпотентность: повтор с тем же client_msg_id не создаёт новую запись.
    QSqlQuery existing(m_db.connection());
    existing.prepare(QStringLiteral(
        "SELECT id, sent_at FROM messages "
        "WHERE sender_id = ? AND client_msg_id = ?"));
    existing.addBindValue(senderId);
    existing.addBindValue(cleanClientId);
    if (!existing.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot check message idempotency: %1")
                .arg(existing.lastError().text()));
    }
    if (existing.next()) {
        return ServiceResult::success(
            QJsonObject{{QStringLiteral("server_id"),
                         static_cast<double>(existing.value(0).toLongLong())},
                        {QStringLiteral("sent_at"),
                         static_cast<double>(existing.value(1).toLongLong())}});
    }

    const qint64 sentAt = nowMs();
    QSqlQuery insert(m_db.connection());
    insert.prepare(QStringLiteral(
        "INSERT INTO messages "
        "(sender_id, receiver_id, client_msg_id, body, msg_type, sent_at) "
        "VALUES (?, ?, ?, ?, 'text', ?)"));
    insert.addBindValue(senderId);
    insert.addBindValue(recipient->id);
    insert.addBindValue(cleanClientId);
    insert.addBindValue(body);
    insert.addBindValue(sentAt);

    if (!insert.exec()) {
        // Гонка двух одинаковых запросов: возвращаем уже созданное сообщение.
        QSqlQuery retry(m_db.connection());
        retry.prepare(QStringLiteral(
            "SELECT id, sent_at FROM messages "
            "WHERE sender_id = ? AND client_msg_id = ?"));
        retry.addBindValue(senderId);
        retry.addBindValue(cleanClientId);
        if (retry.exec() && retry.next()) {
            return ServiceResult::success(
                QJsonObject{{QStringLiteral("server_id"),
                             static_cast<double>(retry.value(0).toLongLong())},
                            {QStringLiteral("sent_at"),
                             static_cast<double>(retry.value(1).toLongLong())}});
        }

        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot store message: %1")
                .arg(insert.lastError().text()));
    }

    const qint64 serverId = insert.lastInsertId().toLongLong();

    if (const Session* session = m_sessions.find(recipient->id);
        session && session->connection) {
        session->connection->sendEvent(
            QStringLiteral("message.new"),
            QJsonObject{{QStringLiteral("message"), fetchMessage(serverId)}});
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("server_id"),
                     static_cast<double>(serverId)},
                    {QStringLiteral("sent_at"),
                     static_cast<double>(sentAt)}});
}

ServiceResult MessageService::createFileMessage(qint64 senderId,
                                                qint64 receiverId,
                                                const QString& clientMsgId,
                                                qint64 fileId, qint64 sentAt)
{
    QSqlQuery existing(m_db.connection());
    existing.prepare(QStringLiteral(
        "SELECT id, sent_at FROM messages WHERE file_id = ?"));
    existing.addBindValue(fileId);
    if (!existing.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot check file message: %1")
                .arg(existing.lastError().text()));
    }
    if (existing.next()) {
        return ServiceResult::success(
            QJsonObject{{QStringLiteral("server_id"),
                         static_cast<double>(existing.value(0).toLongLong())},
                        {QStringLiteral("sent_at"),
                         static_cast<double>(existing.value(1).toLongLong())}});
    }

    QSqlQuery insert(m_db.connection());
    insert.prepare(QStringLiteral(
        "INSERT INTO messages "
        "(sender_id, receiver_id, client_msg_id, body, msg_type, file_id, "
        " sent_at) "
        "VALUES (?, ?, ?, NULL, 'file', ?, ?)"));
    insert.addBindValue(senderId);
    insert.addBindValue(receiverId);
    insert.addBindValue(clientMsgId);
    insert.addBindValue(fileId);
    insert.addBindValue(sentAt);
    if (!insert.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot create file message: %1")
                .arg(insert.lastError().text()));
    }

    const qint64 serverId = insert.lastInsertId().toLongLong();

    if (const Session* session = m_sessions.find(receiverId);
        session && session->connection) {
        session->connection->sendEvent(
            QStringLiteral("message.new"),
            QJsonObject{{QStringLiteral("message"), fetchMessage(serverId)}});
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("server_id"),
                     static_cast<double>(serverId)},
                    {QStringLiteral("sent_at"),
                     static_cast<double>(sentAt)}});
}

ServiceResult MessageService::offline(qint64 userId,
                                      std::optional<qint64> afterId,
                                      int limit)
{
    const int pageSize = clampLimit(limit, icq::limits::kOfflinePageSize);

    QString sql = messageSelect();
    sql += QStringLiteral(
        "WHERE m.receiver_id = ? AND m.delivered_at IS NULL ");
    if (afterId) {
        sql += QStringLiteral("AND m.id > ? ");
    }
    sql += QStringLiteral("ORDER BY m.id ASC LIMIT ?");

    QSqlQuery query(m_db.connection());
    query.prepare(sql);
    query.addBindValue(userId);
    if (afterId) {
        query.addBindValue(*afterId);
    }
    query.addBindValue(pageSize + 1);

    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot read offline messages: %1")
                .arg(query.lastError().text()));
    }

    QJsonArray messages;
    int count = 0;
    while (query.next()) {
        ++count;
        if (count > pageSize) {
            break;
        }
        messages.append(buildMessage(query));
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("messages"), messages},
                    {QStringLiteral("has_more"), count > pageSize}});
}

ServiceResult MessageService::history(qint64 userId, qint64 peerUin,
                                      std::optional<qint64> beforeId,
                                      int limit)
{
    const auto peer = m_users.byUin(peerUin);
    if (!peer) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }

    const int pageSize = clampLimit(limit, icq::limits::kHistoryPageSize);

    QString sql = messageSelect();
    sql += QStringLiteral(
        "WHERE ((m.sender_id = ? AND m.receiver_id = ?) "
        "    OR (m.sender_id = ? AND m.receiver_id = ?)) ");
    if (beforeId) {
        sql += QStringLiteral("AND m.id < ? ");
    }
    sql += QStringLiteral("ORDER BY m.id DESC LIMIT ?");

    QSqlQuery query(m_db.connection());
    query.prepare(sql);
    query.addBindValue(userId);
    query.addBindValue(peer->id);
    query.addBindValue(peer->id);
    query.addBindValue(userId);
    if (beforeId) {
        query.addBindValue(*beforeId);
    }
    query.addBindValue(pageSize + 1);

    if (!query.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot read history: %1")
                .arg(query.lastError().text()));
    }

    QJsonArray messages;
    int count = 0;
    while (query.next()) {
        ++count;
        if (count > pageSize) {
            break;
        }
        messages.append(buildMessage(query));
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("messages"), messages},
                    {QStringLiteral("has_more"), count > pageSize}});
}

ServiceResult MessageService::delivered(qint64 userId,
                                        const QList<qint64>& serverIds)
{
    if (serverIds.isEmpty()) {
        return ServiceResult::success();
    }
    if (serverIds.size() > 500) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("too many server_ids"));
    }

    const auto user = m_users.byId(userId);
    if (!user) {
        return ServiceResult::failure(ErrorCode::Internal,
                                      QStringLiteral("user not found"));
    }

    const qint64 deliveredAt = nowMs();
    QHash<qint64, QJsonArray> bySender;

    for (qint64 serverId : serverIds) {
        QSqlQuery update(m_db.connection());
        update.prepare(QStringLiteral(
            "UPDATE messages SET delivered_at = ? "
            "WHERE id = ? AND receiver_id = ? AND delivered_at IS NULL"));
        update.addBindValue(deliveredAt);
        update.addBindValue(serverId);
        update.addBindValue(userId);
        if (!update.exec()) {
            return ServiceResult::failure(
                ErrorCode::Internal,
                QStringLiteral("cannot mark message delivered: %1")
                    .arg(update.lastError().text()));
        }
        if (update.numRowsAffected() == 0) {
            continue;
        }

        QSqlQuery row(m_db.connection());
        row.prepare(QStringLiteral(
            "SELECT sender_id, client_msg_id FROM messages WHERE id = ?"));
        row.addBindValue(serverId);
        if (!row.exec() || !row.next()) {
            continue;
        }

        const qint64 senderId = row.value(0).toLongLong();
        bySender[senderId].append(
            QJsonObject{{QStringLiteral("server_id"),
                         static_cast<double>(serverId)},
                        {QStringLiteral("client_msg_id"),
                         row.value(1).toString()}});
    }

    for (auto it = bySender.constBegin(); it != bySender.constEnd(); ++it) {
        const Session* session = m_sessions.find(it.key());
        if (!session || !session->connection) {
            continue;
        }
        session->connection->sendEvent(
            QStringLiteral("message.delivered"),
            QJsonObject{
                {QStringLiteral("peer_uin"),
                 static_cast<double>(user->uin)},
                {QStringLiteral("items"), it.value()},
                {QStringLiteral("delivered_at"),
                 static_cast<double>(deliveredAt)}});
    }

    return ServiceResult::success();
}

ServiceResult MessageService::read(qint64 userId, qint64 peerUin,
                                   qint64 upToServerId)
{
    const auto peer = m_users.byUin(peerUin);
    if (!peer) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }

    const auto user = m_users.byId(userId);
    if (!user) {
        return ServiceResult::failure(ErrorCode::Internal,
                                      QStringLiteral("user not found"));
    }

    const qint64 readAt = nowMs();
    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE messages SET read_at = ? "
        "WHERE sender_id = ? AND receiver_id = ? AND id <= ? "
        "  AND read_at IS NULL"));
    update.addBindValue(readAt);
    update.addBindValue(peer->id);
    update.addBindValue(userId);
    update.addBindValue(upToServerId);
    if (!update.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot mark messages read: %1")
                .arg(update.lastError().text()));
    }

    const int updated = update.numRowsAffected();

    if (const Session* session = m_sessions.find(peer->id);
        session && session->connection) {
        session->connection->sendEvent(
            QStringLiteral("message.read"),
            QJsonObject{
                {QStringLiteral("peer_uin"),
                 static_cast<double>(user->uin)},
                {QStringLiteral("up_to_server_id"),
                 static_cast<double>(upToServerId)},
                {QStringLiteral("read_at"),
                 static_cast<double>(readAt)}});
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("updated"), updated}});
}

QJsonObject MessageService::fetchMessage(qint64 serverId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(messageSelect() + QStringLiteral("WHERE m.id = ?"));
    query.addBindValue(serverId);
    if (!query.exec() || !query.next()) {
        return {};
    }
    return buildMessage(query);
}

} // namespace icq::server
