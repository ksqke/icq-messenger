#include "icq/client/local_store.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

#include <algorithm>
#include <QUuid>

namespace icq::client {

namespace {

QString connectionName()
{
    return QStringLiteral("icq_client_%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

} // namespace

LocalStore::LocalStore(QString path)
    : m_path(std::move(path))
{
}

LocalStore::~LocalStore()
{
    close();
}

QString LocalStore::pathForUser(qint64 uin)
{
    QString directory = QStandardPaths::writableLocation(
        QStandardPaths::AppDataLocation);
    if (directory.isEmpty()) {
        directory = QDir::homePath() + QStringLiteral("/.icq");
    }
    return QDir(directory).filePath(
        QStringLiteral("history-%1.db").arg(uin));
}

bool LocalStore::open(QString* error)
{
    close();

    const QString directory = QFileInfo(m_path).absolutePath();
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        if (error) {
            *error = QStringLiteral("cannot create %1").arg(directory);
        }
        return false;
    }

    m_connectionName = connectionName();
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                     m_connectionName);
    m_db.setDatabaseName(m_path);
    if (!m_db.open()) {
        if (error) {
            *error = QStringLiteral("cannot open history %1: %2")
                         .arg(m_path, m_db.lastError().text());
        }
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
        return false;
    }

    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS messages ("
            "  peer_uin     INTEGER NOT NULL,"
            "  client_msg_id TEXT NOT NULL,"
            "  server_id    INTEGER NOT NULL DEFAULT 0,"
            "  from_uin     INTEGER NOT NULL,"
            "  to_uin       INTEGER NOT NULL,"
            "  body         TEXT,"
            "  is_file      INTEGER NOT NULL DEFAULT 0,"
            "  sent_at      INTEGER NOT NULL,"
            "  delivered    INTEGER NOT NULL DEFAULT 0,"
            "  read         INTEGER NOT NULL DEFAULT 0,"
            "  transfer_id  INTEGER,"
            "  filename     TEXT,"
            "  size         INTEGER,"
            "  mime         TEXT,"
            "  sha256       TEXT,"
            "  file_status  TEXT,"
            "  local_path   TEXT,"
            "  PRIMARY KEY (peer_uin, client_msg_id)"
            ")"))
        || !query.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_history_peer "
            "ON messages(peer_uin, sent_at)"))

        || !query.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_history_transfer "
            "ON messages(transfer_id)"))) {
        if (error) {
            *error = QStringLiteral("cannot prepare history: %1")
                         .arg(query.lastError().text());
        }
        close();
        return false;
    }

    return true;
}

void LocalStore::close()
{
    if (!m_db.isValid()) {
        return;
    }

    m_db.close();
    m_db = QSqlDatabase();
    if (!m_connectionName.isEmpty()) {
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
    }
}

void LocalStore::saveMessage(qint64 peerUin, const ChatMessage& message)
{
    if (!isOpen() || peerUin <= 0 || message.clientMsgId.isEmpty()) {
        return;
    }

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO messages "
        "(peer_uin, client_msg_id, server_id, from_uin, to_uin, body, "
        " is_file, sent_at, delivered, read, transfer_id, filename, size, "
        " mime, sha256, file_status, local_path) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(peer_uin, client_msg_id) DO UPDATE SET "
        "  server_id = excluded.server_id,"
        "  delivered = excluded.delivered,"
        "  read = excluded.read,"
        "  file_status = excluded.file_status,"
        "  local_path = excluded.local_path,"
        "  transfer_id = COALESCE(excluded.transfer_id, messages.transfer_id)"));

    query.addBindValue(peerUin);
    query.addBindValue(message.clientMsgId);
    query.addBindValue(message.serverId);
    query.addBindValue(message.fromUin);
    query.addBindValue(message.toUin);
    query.addBindValue(message.body.isEmpty() ? QVariant()
                                              : QVariant(message.body));
    query.addBindValue(message.isFile ? 1 : 0);
    query.addBindValue(message.sentAt);
    query.addBindValue(message.delivered ? 1 : 0);
    query.addBindValue(message.read ? 1 : 0);
    if (message.file.transferId > 0) {
        query.addBindValue(message.file.transferId);
    } else {
        query.addBindValue(QVariant());
    }
    query.addBindValue(message.file.filename.isEmpty()
                           ? QVariant()
                           : QVariant(message.file.filename));
    query.addBindValue(message.file.size);
    query.addBindValue(message.file.mime.isEmpty() ? QVariant()
                                                   : QVariant(message.file.mime));
    query.addBindValue(message.file.sha256.isEmpty()
                           ? QVariant()
                           : QVariant(message.file.sha256));
    query.addBindValue(message.file.status.isEmpty()
                           ? QVariant()
                           : QVariant(message.file.status));
    query.addBindValue(message.file.localPath.isEmpty()
                           ? QVariant()
                           : QVariant(message.file.localPath));
    query.exec();
}

void LocalStore::saveMessages(qint64 peerUin,
                              const QList<ChatMessage>& messages)
{
    if (!isOpen()) {
        return;
    }

    m_db.transaction();
    for (const ChatMessage& message : messages) {
        saveMessage(peerUin, message);
    }
    m_db.commit();
}

QList<ChatMessage> LocalStore::loadDialog(qint64 peerUin, int limit) const
{
    QList<ChatMessage> messages;
    if (!isOpen() || peerUin <= 0) {
        return messages;
    }

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT server_id, client_msg_id, from_uin, to_uin, body, is_file, "
        "       sent_at, delivered, read, transfer_id, filename, size, "
        "       mime, sha256, file_status, local_path "
        "FROM messages WHERE peer_uin = ? "
        "ORDER BY sent_at DESC, server_id DESC LIMIT ?"));

    // Берём последние limit сообщений, затем разворачиваем в хронологию.
    query.addBindValue(peerUin);
    query.addBindValue(limit);
    if (!query.exec()) {
        return messages;
    }

    while (query.next()) {
        ChatMessage message;
        message.serverId = query.value(0).toLongLong();
        message.clientMsgId = query.value(1).toString();
        message.fromUin = query.value(2).toLongLong();
        message.toUin = query.value(3).toLongLong();
        message.body = query.value(4).toString();
        message.isFile = query.value(5).toInt() != 0;
        message.sentAt = query.value(6).toLongLong();
        message.delivered = query.value(7).toInt() != 0;
        message.read = query.value(8).toInt() != 0;
        message.file.transferId = query.value(9).toLongLong();
        message.file.filename = query.value(10).toString();
        message.file.size = query.value(11).toLongLong();
        message.file.mime = query.value(12).toString();
        message.file.sha256 = query.value(13).toString();
        message.file.status = query.value(14).toString();
        message.file.localPath = query.value(15).toString();
        messages.append(message);
    }

    // Запрос взял последние limit, в модель нужно вернуть хронологию.
    std::reverse(messages.begin(), messages.end());
    return messages;
}

void LocalStore::markDelivered(qint64 peerUin, qint64 serverId)
{
    if (!isOpen() || serverId <= 0) {
        return;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE messages SET delivered = 1 "
        "WHERE peer_uin = ? AND server_id = ?"));
    query.addBindValue(peerUin);
    query.addBindValue(serverId);
    query.exec();
}

void LocalStore::markRead(qint64 peerUin, qint64 upToServerId)
{
    if (!isOpen() || upToServerId <= 0) {
        return;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE messages SET read = 1, delivered = 1 "
        "WHERE peer_uin = ? AND server_id > 0 AND server_id <= ?"));
    query.addBindValue(peerUin);
    query.addBindValue(upToServerId);
    query.exec();
}

void LocalStore::updateFileStatus(qint64 peerUin, qint64 transferId,
                                  const QString& status,
                                  const QString& localPath)
{
    if (!isOpen() || transferId <= 0) {
        return;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE messages SET file_status = ?, "
        "  local_path = COALESCE(NULLIF(?, ''), local_path) "
        "WHERE peer_uin = ? AND transfer_id = ?"));
    query.addBindValue(status);
    query.addBindValue(localPath);
    query.addBindValue(peerUin);
    query.addBindValue(transferId);
    query.exec();
}

} // namespace icq::client
