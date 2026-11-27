#include "icq/server/file_service.h"

#include "icq/limits.h"
#include "icq/server/client_connection.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/message_service.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>

namespace icq::server {

struct FileService::Transfer {
    qint64 id = 0;
    qint64 senderId = 0;
    qint64 receiverId = 0;
    qint64 senderUin = 0;
    qint64 receiverUin = 0;
    QString clientMsgId;
    QString filename;
    qint64 size = 0;
    QString mime;
    QString sha256;
    QString status;
    QString storagePath;
    qint64 bytesTransferred = 0;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
    std::optional<qint64> uploadedAt;
    std::optional<qint64> expiresAt;
    std::optional<qint64> completedAt;
    QString error;
};

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString transferSelect()
{
    return QStringLiteral(
        "SELECT f.id, f.sender_id, f.receiver_id, su.uin, ru.uin, "
        "       f.client_msg_id, f.filename, f.size, f.mime, f.sha256, "
        "       f.status, f.storage_path, f.bytes_transferred, "
        "       f.created_at, f.updated_at, f.uploaded_at, f.expires_at, "
        "       f.completed_at, f.error "
        "FROM file_transfers f "
        "JOIN users su ON su.id = f.sender_id "
        "JOIN users ru ON ru.id = f.receiver_id ");
}

QJsonValue optionalNumber(const std::optional<qint64>& value)
{
    if (!value) {
        return QJsonValue::Null;
    }
    return QJsonValue(static_cast<double>(*value));
}

bool isSha256Hex(const QString& value)
{
    if (value.size() != 64) {
        return false;
    }
    for (const QChar ch : value) {
        const ushort c = ch.unicode();
        const bool digit = c >= '0' && c <= '9';
        const bool lower = c >= 'a' && c <= 'f';
        const bool upper = c >= 'A' && c <= 'F';
        if (!digit && !lower && !upper) {
            return false;
        }
    }
    return true;
}

bool isValidFilename(const QString& filename)
{
    if (filename.trimmed().isEmpty()
        || filename.size() > icq::limits::kMaxFilenameLength) {
        return false;
    }
    for (const QChar ch : filename) {
        if (ch.unicode() < 0x20 || ch == QLatin1Char('/')
            || ch == QLatin1Char('\\')) {
            return false;
        }
    }
    return true;
}

bool activeStatus(const QString& status)
{
    return status == QLatin1String("uploading")
        || status == QLatin1String("stored")
        || status == QLatin1String("accepted")
        || status == QLatin1String("downloading");
}

QString sha256OfFile(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = file.errorString();
        }
        return {};
    }

    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        if (error) {
            *error = file.errorString();
        }
        return {};
    }
    return QString::fromLatin1(hash.result().toHex());
}

} // namespace

FileService::FileService(Database& db, SessionManager& sessions,
                         UserRepository& users, ContactService& contacts,
                         MessageService& messages, QString filesRoot)
    : m_db(db)
    , m_sessions(sessions)
    , m_users(users)
    , m_contacts(contacts)
    , m_messages(messages)
    , m_filesRoot(std::move(filesRoot))
{
}

QString FileService::tempPath(qint64 transferId) const
{
    return QDir(m_filesRoot).filePath(
        QStringLiteral("tmp/%1.part").arg(transferId));
}

QString FileService::finalPath(qint64 transferId) const
{
    return QDir(m_filesRoot).filePath(
        QStringLiteral("store/%1").arg(transferId));
}

bool FileService::initialize(QString* error)
{
    const QString tmpDir = QDir(m_filesRoot).filePath(QStringLiteral("tmp"));
    const QString storeDir =
        QDir(m_filesRoot).filePath(QStringLiteral("store"));

    if (!QDir().mkpath(tmpDir) || !QDir().mkpath(storeDir)) {
        if (error) {
            *error = QStringLiteral("cannot create file storage %1")
                         .arg(m_filesRoot);
        }
        return false;
    }
    QFile::setPermissions(tmpDir, QFileDevice::ReadOwner
                                       | QFileDevice::WriteOwner
                                       | QFileDevice::ExeOwner);
    QFile::setPermissions(storeDir, QFileDevice::ReadOwner
                                         | QFileDevice::WriteOwner
                                         | QFileDevice::ExeOwner);

    // Незавершённые загрузки не переживают рестарт.
    QSqlQuery uploading(m_db.connection());
    uploading.prepare(QStringLiteral(
        "SELECT id FROM file_transfers WHERE status = 'uploading'"));
    if (!uploading.exec()) {
        if (error) {
            *error = QStringLiteral("cannot scan uploads: %1")
                         .arg(uploading.lastError().text());
        }
        return false;
    }

    QList<qint64> abandoned;
    while (uploading.next()) {
        abandoned.append(uploading.value(0).toLongLong());
    }
    for (qint64 id : abandoned) {
        QFile::remove(tempPath(id));
        updateStatus(id, QStringLiteral("failed"),
                     QStringLiteral("upload interrupted by server restart"));
    }

    QSqlQuery downloading(m_db.connection());
    downloading.prepare(QStringLiteral(
        "UPDATE file_transfers SET status = 'accepted', updated_at = ? "
        "WHERE status = 'downloading'"));
    downloading.addBindValue(nowMs());
    downloading.exec();

    // Проверяем, что файлы, которые считаются сохранёнными, на месте.
    QSqlQuery stored(m_db.connection());
    stored.prepare(QStringLiteral(
        "SELECT id, storage_path FROM file_transfers "
        "WHERE status IN ('stored','accepted','downloading')"));
    if (!stored.exec()) {
        if (error) {
            *error = QStringLiteral("cannot scan stored files: %1")
                         .arg(stored.lastError().text());
        }
        return false;
    }

    QList<qint64> missing;
    while (stored.next()) {
        const qint64 id = stored.value(0).toLongLong();
        const QString path = stored.value(1).toString();
        const QString absolute =
            path.isEmpty() ? finalPath(id)
                           : QDir(m_filesRoot).filePath(path);
        if (!QFileInfo::exists(absolute)) {
            missing.append(id);
        }
    }
    for (qint64 id : missing) {
        updateStatus(id, QStringLiteral("failed"),
                     QStringLiteral("stored file is missing"));
    }

    return true;
}

bool FileService::load(qint64 transferId, Transfer* transfer) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(transferSelect() + QStringLiteral("WHERE f.id = ?"));
    query.addBindValue(transferId);
    if (!query.exec() || !query.next()) {
        return false;
    }

    transfer->id = query.value(0).toLongLong();
    transfer->senderId = query.value(1).toLongLong();
    transfer->receiverId = query.value(2).toLongLong();
    transfer->senderUin = query.value(3).toLongLong();
    transfer->receiverUin = query.value(4).toLongLong();
    transfer->clientMsgId = query.value(5).toString();
    transfer->filename = query.value(6).toString();
    transfer->size = query.value(7).toLongLong();
    transfer->mime = query.value(8).isNull() ? QString()
                                             : query.value(8).toString();
    transfer->sha256 = query.value(9).toString();
    transfer->status = query.value(10).toString();
    transfer->storagePath = query.value(11).isNull()
                                ? QString()
                                : query.value(11).toString();
    transfer->bytesTransferred = query.value(12).toLongLong();
    transfer->createdAt = query.value(13).toLongLong();
    transfer->updatedAt = query.value(14).toLongLong();
    if (!query.value(15).isNull()) {
        transfer->uploadedAt = query.value(15).toLongLong();
    }
    if (!query.value(16).isNull()) {
        transfer->expiresAt = query.value(16).toLongLong();
    }
    if (!query.value(17).isNull()) {
        transfer->completedAt = query.value(17).toLongLong();
    }
    transfer->error = query.value(18).isNull() ? QString()
                                               : query.value(18).toString();
    return true;
}

bool FileService::updateStatus(qint64 transferId, const QString& status,
                               const QString& error)
{
    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE file_transfers SET status = ?, error = ?, updated_at = ? "
        "WHERE id = ?"));
    update.addBindValue(status);
    update.addBindValue(error.isEmpty() ? QVariant() : QVariant(error));
    update.addBindValue(nowMs());
    update.addBindValue(transferId);
    return update.exec();
}

void FileService::notify(qint64 userId, const QString& event,
                         const QJsonObject& payload)
{
    const Session* session = m_sessions.find(userId);
    if (session && session->connection) {
        session->connection->sendEvent(event, payload);
    }
}

void FileService::notifyBoth(const Transfer& transfer, const QString& event,
                             const QJsonObject& extra)
{
    QJsonObject payload = extra;
    payload.insert(QStringLiteral("transfer_id"),
                   static_cast<double>(transfer.id));
    notify(transfer.senderId, event, payload);
    notify(transfer.receiverId, event, payload);
}

QJsonObject FileService::transferJson(const Transfer& transfer) const
{
    QJsonObject json;
    json.insert(QStringLiteral("transfer_id"),
                static_cast<double>(transfer.id));
    json.insert(QStringLiteral("from_uin"),
                static_cast<double>(transfer.senderUin));
    json.insert(QStringLiteral("to_uin"),
                static_cast<double>(transfer.receiverUin));
    json.insert(QStringLiteral("client_msg_id"), transfer.clientMsgId);
    json.insert(QStringLiteral("filename"), transfer.filename);
    json.insert(QStringLiteral("size"), static_cast<double>(transfer.size));
    json.insert(QStringLiteral("mime"),
                transfer.mime.isEmpty() ? QJsonValue(QJsonValue::Null)
                                        : QJsonValue(transfer.mime));
    json.insert(QStringLiteral("sha256"), transfer.sha256);
    json.insert(QStringLiteral("status"), transfer.status);
    json.insert(QStringLiteral("bytes_transferred"),
                static_cast<double>(transfer.bytesTransferred));
    json.insert(QStringLiteral("created_at"),
                static_cast<double>(transfer.createdAt));
    json.insert(QStringLiteral("updated_at"),
                static_cast<double>(transfer.updatedAt));
    json.insert(QStringLiteral("uploaded_at"),
                optionalNumber(transfer.uploadedAt));
    json.insert(QStringLiteral("expires_at"),
                optionalNumber(transfer.expiresAt));
    json.insert(QStringLiteral("completed_at"),
                optionalNumber(transfer.completedAt));
    json.insert(QStringLiteral("error"),
                transfer.error.isEmpty()
                    ? QJsonValue(QJsonValue::Null)
                    : QJsonValue(transfer.error));
    return json;
}

void FileService::removeFiles(const Transfer& transfer)
{
    QFile::remove(tempPath(transfer.id));
    QFile::remove(finalPath(transfer.id));
}

qint64 FileService::activeBytes(qint64 senderId, qint64 excludeId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT COALESCE(SUM(size), 0) FROM file_transfers "
        "WHERE sender_id = ? AND id <> ? "
        "  AND status IN ('uploading','stored','accepted','downloading')"));
    query.addBindValue(senderId);
    query.addBindValue(excludeId);
    if (!query.exec() || !query.next()) {
        return 0;
    }
    return query.value(0).toLongLong();
}

qint64 FileService::globalActiveBytes(qint64 excludeId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT COALESCE(SUM(size), 0) FROM file_transfers "
        "WHERE id <> ? "
        "  AND status IN ('uploading','stored','accepted','downloading')"));
    query.addBindValue(excludeId);
    if (!query.exec() || !query.next()) {
        return 0;
    }
    return query.value(0).toLongLong();
}

ServiceResult FileService::offer(qint64 senderId, qint64 toUin,
                                 const QString& clientMsgId,
                                 const QString& filename, qint64 size,
                                 const QString& mime, const QString& sha256)
{
    const QString cleanClientId = clientMsgId.trimmed();
    if (cleanClientId.isEmpty() || cleanClientId.size() > 128) {
        return ServiceResult::failure(ErrorCode::ValidationFailed,
                                      QStringLiteral("invalid client_msg_id"));
    }
    if (!isValidFilename(filename)) {
        return ServiceResult::failure(ErrorCode::ValidationFailed,
                                      QStringLiteral("invalid filename"));
    }
    if (size < 0 || size > icq::limits::kMaxFileSize) {
        return ServiceResult::failure(
            ErrorCode::FileTooLarge,
            QStringLiteral("file size exceeds %1 bytes")
                .arg(icq::limits::kMaxFileSize));
    }
    if (!isSha256Hex(sha256)) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("sha256 must be 64 hex characters"));
    }

    // Идемпотентность: повтор offer возвращает существующую передачу.
    QSqlQuery existing(m_db.connection());
    existing.prepare(QStringLiteral(
        "SELECT id, status, created_at FROM file_transfers "
        "WHERE sender_id = ? AND client_msg_id = ?"));
    existing.addBindValue(senderId);
    existing.addBindValue(cleanClientId);
    if (!existing.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot check transfer: %1")
                .arg(existing.lastError().text()));
    }
    if (existing.next()) {
        const qint64 transferId = existing.value(0).toLongLong();
        const QString status = existing.value(1).toString();
        const qint64 createdAt = existing.value(2).toLongLong();
        return ServiceResult::success(QJsonObject{
            {QStringLiteral("transfer_id"), static_cast<double>(transferId)},
            {QStringLiteral("upload_expires_at"),
             static_cast<double>(createdAt + icq::limits::kUploadTtlMs)},
            {QStringLiteral("chunk_size"), icq::limits::kFileChunkSize},
            {QStringLiteral("status"), status}});
    }

    const auto recipient = m_users.byUin(toUin);
    if (!recipient) {
        return ServiceResult::failure(ErrorCode::UserNotFound,
                                      QStringLiteral("user not found"));
    }
    if (recipient->id == senderId) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("cannot send a file to yourself"));
    }
    if (m_contacts.isBlocked(senderId, recipient->id)) {
        return ServiceResult::failure(ErrorCode::Blocked,
                                      QStringLiteral("file blocked"));
    }

    QSqlQuery count(m_db.connection());
    count.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM file_transfers "
        "WHERE sender_id = ? "
        "  AND status IN ('uploading','stored','accepted','downloading')"));
    count.addBindValue(senderId);
    if (!count.exec() || !count.next()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot count active transfers: %1")
                .arg(count.lastError().text()));
    }
    if (count.value(0).toInt() >= icq::limits::kMaxActiveTransfers) {
        return ServiceResult::failure(
            ErrorCode::TransferLimit,
            QStringLiteral("too many active transfers"));
    }

    if (activeBytes(senderId) + size > icq::limits::kUserQuotaBytes) {
        return ServiceResult::failure(
            ErrorCode::QuotaExceeded,
            QStringLiteral("user storage quota exceeded"));
    }
    if (globalActiveBytes() + size > icq::limits::kGlobalQuotaBytes) {
        return ServiceResult::failure(
            ErrorCode::QuotaExceeded,
            QStringLiteral("global storage quota exceeded"));
    }

    const qint64 createdAt = nowMs();
    QSqlQuery insert(m_db.connection());
    insert.prepare(QStringLiteral(
        "INSERT INTO file_transfers "
        "(sender_id, receiver_id, client_msg_id, filename, size, mime, "
        " sha256, status, bytes_transferred, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, 'uploading', 0, ?, ?)"));
    insert.addBindValue(senderId);
    insert.addBindValue(recipient->id);
    insert.addBindValue(cleanClientId);
    insert.addBindValue(filename);
    insert.addBindValue(size);
    insert.addBindValue(mime.isEmpty() ? QVariant() : QVariant(mime));
    insert.addBindValue(sha256.toLower());
    insert.addBindValue(createdAt);
    insert.addBindValue(createdAt);
    if (!insert.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot create transfer: %1")
                .arg(insert.lastError().text()));
    }

    const qint64 transferId = insert.lastInsertId().toLongLong();

    return ServiceResult::success(QJsonObject{
        {QStringLiteral("transfer_id"), static_cast<double>(transferId)},
        {QStringLiteral("upload_expires_at"),
         static_cast<double>(createdAt + icq::limits::kUploadTtlMs)},
        {QStringLiteral("chunk_size"), icq::limits::kFileChunkSize}});
}

ServiceResult FileService::uploadChunk(qint64 senderId, qint64 transferId,
                                       qint64 offset, const QByteArray& data)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.senderId != senderId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the sender"));
    }
    if (transfer.status != QLatin1String("uploading")) {
        return ServiceResult::failure(ErrorCode::TransferState,
                                      QStringLiteral("transfer is not uploading"));
    }
    if (offset != transfer.bytesTransferred) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("offset does not match bytes_transferred"));
    }
    if (data.isEmpty() || data.size() > icq::limits::kFileChunkSize) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("chunk size must be in range 1..%1")
                .arg(icq::limits::kFileChunkSize));
    }
    if (transfer.bytesTransferred + data.size() > transfer.size) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("chunk exceeds declared file size"));
    }

    QFile file(tempPath(transferId));
    if (!file.open(QIODevice::ReadWrite)) {
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("cannot open upload file: %1")
                .arg(file.errorString()));
    }
    if (file.size() != offset) {
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("upload file is out of sync"));
    }
    if (!file.seek(offset) || file.write(data) != data.size()
        || !file.flush()) {
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("cannot write upload file: %1")
                .arg(file.errorString()));
    }
    file.close();
    QFile::setPermissions(tempPath(transferId),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE file_transfers "
        "SET bytes_transferred = ?, updated_at = ? WHERE id = ?"));
    update.addBindValue(offset + data.size());
    update.addBindValue(nowMs());
    update.addBindValue(transferId);
    if (!update.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot update transfer: %1")
                .arg(update.lastError().text()));
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("received"),
                     static_cast<double>(offset + data.size())}});
}

ServiceResult FileService::uploadComplete(qint64 senderId, qint64 transferId,
                                          const QString& sha256)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.senderId != senderId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the sender"));
    }

    if (transfer.status == QLatin1String("stored")) {
        QSqlQuery message(m_db.connection());
        message.prepare(QStringLiteral(
            "SELECT id, sent_at FROM messages WHERE file_id = ?"));
        message.addBindValue(transferId);
        if (!message.exec() || !message.next()) {
            return ServiceResult::failure(
                ErrorCode::Internal,
                QStringLiteral("file message is missing"));
        }
        return ServiceResult::success(QJsonObject{
            {QStringLiteral("server_id"),
             static_cast<double>(message.value(0).toLongLong())},
            {QStringLiteral("sent_at"),
             static_cast<double>(message.value(1).toLongLong())},
            {QStringLiteral("status"), QStringLiteral("stored")},
            {QStringLiteral("expires_at"),
             optionalNumber(transfer.expiresAt)}});
    }

    if (transfer.status != QLatin1String("uploading")) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer is not uploading"));
    }
    if (transfer.bytesTransferred != transfer.size) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("upload is incomplete"));
    }

    const QString temp = tempPath(transferId);
    if (transfer.size == 0 && !QFileInfo::exists(temp)) {
        // Пустой файл не требует ни одного чанка.
        QFile empty(temp);
        if (!empty.open(QIODevice::WriteOnly)) {
            return ServiceResult::failure(
                ErrorCode::StorageError,
                QStringLiteral("cannot create empty upload file"));
        }
        empty.close();
    }

    QFileInfo tempInfo(temp);
    if (!tempInfo.exists() || tempInfo.size() != transfer.size) {
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("upload file is missing or truncated"));
    }

    QString hashError;
    const QString actualHash = sha256OfFile(temp, &hashError);
    if (actualHash.isEmpty()) {
        updateStatus(transferId, QStringLiteral("failed"), hashError);
        removeFiles(transfer);
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("cannot hash upload: %1").arg(hashError));
    }
    if (actualHash.compare(sha256, Qt::CaseInsensitive) != 0
        || actualHash.compare(transfer.sha256, Qt::CaseInsensitive) != 0) {
        updateStatus(transferId, QStringLiteral("failed"),
                     QStringLiteral("checksum mismatch"));
        removeFiles(transfer);
        notifyBoth(transfer, QStringLiteral("file.failed"),
                   QJsonObject{{QStringLiteral("code"),
                                QStringLiteral("CHECKSUM_MISMATCH")},
                               {QStringLiteral("message"),
                                QStringLiteral("upload checksum mismatch")}});
        return ServiceResult::failure(ErrorCode::ChecksumMismatch,
                                      QStringLiteral("upload checksum mismatch"));
    }

    const QString final = finalPath(transferId);
    if (!QFile::rename(temp, final)) {
        updateStatus(transferId, QStringLiteral("failed"),
                     QStringLiteral("cannot move file into storage"));
        removeFiles(transfer);
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("cannot move file into storage"));
    }
    QFile::setPermissions(final,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    const qint64 uploadedAt = nowMs();
    const qint64 expiresAt = uploadedAt + icq::limits::kStorageTtlMs;

    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE file_transfers "
        "SET status = 'stored', storage_path = ?, uploaded_at = ?, "
        "    expires_at = ?, updated_at = ?, error = NULL "
        "WHERE id = ?"));
    update.addBindValue(QStringLiteral("store/%1").arg(transferId));
    update.addBindValue(uploadedAt);
    update.addBindValue(expiresAt);
    update.addBindValue(uploadedAt);
    update.addBindValue(transferId);
    if (!update.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot finalize transfer: %1")
                .arg(update.lastError().text()));
    }

    const ServiceResult message = m_messages.createFileMessage(
        transfer.senderId, transfer.receiverId, transfer.clientMsgId,
        transferId, uploadedAt);
    if (!message.ok) {
        return message;
    }

    notify(transfer.senderId, QStringLiteral("file.stored"),
           QJsonObject{{QStringLiteral("transfer_id"),
                        static_cast<double>(transferId)}});

    QJsonObject payload = message.payload;
    payload.insert(QStringLiteral("status"), QStringLiteral("stored"));
    payload.insert(QStringLiteral("expires_at"),
                   static_cast<double>(expiresAt));
    return ServiceResult::success(payload);
}

ServiceResult FileService::accept(qint64 receiverId, qint64 transferId)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.receiverId != receiverId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the receiver"));
    }
    if (transfer.status == QLatin1String("accepted")
        || transfer.status == QLatin1String("downloading")) {
        return ServiceResult::success(QJsonObject{
            {QStringLiteral("transfer_id"), static_cast<double>(transfer.id)},
            {QStringLiteral("filename"), transfer.filename},
            {QStringLiteral("size"), static_cast<double>(transfer.size)},
            {QStringLiteral("mime"),
             transfer.mime.isEmpty() ? QJsonValue(QJsonValue::Null)
                                     : QJsonValue(transfer.mime)},
            {QStringLiteral("sha256"), transfer.sha256},
            {QStringLiteral("chunk_size"), icq::limits::kFileChunkSize},
            {QStringLiteral("status"), transfer.status}});
    }
    if (transfer.status != QLatin1String("stored")) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer cannot be accepted"));
    }

    if (!updateStatus(transferId, QStringLiteral("accepted"))) {
        return ServiceResult::failure(ErrorCode::Internal,
                                      QStringLiteral("cannot accept transfer"));
    }
    transfer.status = QStringLiteral("accepted");

    notify(transfer.senderId, QStringLiteral("file.accepted"),
           QJsonObject{{QStringLiteral("transfer_id"),
                        static_cast<double>(transferId)}});

    return ServiceResult::success(QJsonObject{
        {QStringLiteral("transfer_id"), static_cast<double>(transfer.id)},
        {QStringLiteral("filename"), transfer.filename},
        {QStringLiteral("size"), static_cast<double>(transfer.size)},
        {QStringLiteral("mime"),
         transfer.mime.isEmpty() ? QJsonValue(QJsonValue::Null)
                                 : QJsonValue(transfer.mime)},
        {QStringLiteral("sha256"), transfer.sha256},
        {QStringLiteral("chunk_size"), icq::limits::kFileChunkSize},
        {QStringLiteral("status"), QStringLiteral("accepted")}});
}

ServiceResult FileService::downloadChunk(qint64 receiverId, qint64 transferId,
                                         qint64 offset, int maxLen)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.receiverId != receiverId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the receiver"));
    }
    if (transfer.status != QLatin1String("accepted")
        && transfer.status != QLatin1String("downloading")) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer is not ready for download"));
    }
    if (offset < 0 || offset >= transfer.size) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("offset is out of range"));
    }
    if (maxLen <= 0 || maxLen > icq::limits::kFileChunkSize) {
        return ServiceResult::failure(
            ErrorCode::ValidationFailed,
            QStringLiteral("max_len must be in range 1..%1")
                .arg(icq::limits::kFileChunkSize));
    }

    const QString path = transfer.storagePath.isEmpty()
                             ? finalPath(transferId)
                             : QDir(m_filesRoot).filePath(transfer.storagePath);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        updateStatus(transferId, QStringLiteral("failed"),
                     QStringLiteral("stored file is missing"));
        notifyBoth(transfer, QStringLiteral("file.failed"),
                   QJsonObject{{QStringLiteral("code"),
                                QStringLiteral("STORAGE_ERROR")},
                               {QStringLiteral("message"),
                                QStringLiteral("stored file is missing")}});
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("stored file is missing"));
    }
    if (!file.seek(offset)) {
        return ServiceResult::failure(ErrorCode::StorageError,
                                      QStringLiteral("cannot seek file"));
    }

    const qint64 toRead =
        std::min<qint64>(maxLen, transfer.size - offset);
    const QByteArray data = file.read(toRead);
    if (data.size() != toRead) {
        return ServiceResult::failure(
            ErrorCode::StorageError,
            QStringLiteral("cannot read file chunk"));
    }

    if (transfer.status == QLatin1String("accepted")) {
        updateStatus(transferId, QStringLiteral("downloading"));
    }

    return ServiceResult::success(QJsonObject{
        {QStringLiteral("data"),
         QString::fromLatin1(data.toBase64())},
        {QStringLiteral("eof"), offset + data.size() >= transfer.size}});
}

ServiceResult FileService::downloadComplete(qint64 receiverId,
                                            qint64 transferId,
                                            const QString& sha256)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.receiverId != receiverId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the receiver"));
    }
    if (transfer.status == QLatin1String("completed")) {
        return ServiceResult::success(
            QJsonObject{{QStringLiteral("status"),
                         QStringLiteral("completed")}});
    }
    if (transfer.status != QLatin1String("accepted")
        && transfer.status != QLatin1String("downloading")) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer is not downloading"));
    }
    if (sha256.compare(transfer.sha256, Qt::CaseInsensitive) != 0) {
        // Файл остаётся, получатель может скачать заново.
        updateStatus(transferId, QStringLiteral("accepted"),
                     QStringLiteral("download checksum mismatch"));
        return ServiceResult::failure(ErrorCode::ChecksumMismatch,
                                      QStringLiteral("download checksum mismatch"));
    }

    const qint64 completedAt = nowMs();
    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE file_transfers "
        "SET status = 'completed', completed_at = ?, updated_at = ?, "
        "    storage_path = NULL, error = NULL "
        "WHERE id = ?"));
    update.addBindValue(completedAt);
    update.addBindValue(completedAt);
    update.addBindValue(transferId);
    if (!update.exec()) {
        return ServiceResult::failure(
            ErrorCode::Internal,
            QStringLiteral("cannot complete transfer: %1")
                .arg(update.lastError().text()));
    }

    removeFiles(transfer);
    transfer.status = QStringLiteral("completed");
    notifyBoth(transfer, QStringLiteral("file.completed"));

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("status"), QStringLiteral("completed")}});
}

ServiceResult FileService::reject(qint64 receiverId, qint64 transferId,
                                  const QString& reason)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.receiverId != receiverId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not the receiver"));
    }
    if (transfer.status == QLatin1String("rejected")) {
        return ServiceResult::success();
    }
    if (transfer.status != QLatin1String("stored")) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer cannot be rejected"));
    }

    updateStatus(transferId, QStringLiteral("rejected"),
                 reason.isEmpty() ? QString() : reason);
    removeFiles(transfer);

    QJsonObject payload{{QStringLiteral("transfer_id"),
                         static_cast<double>(transferId)}};
    if (!reason.isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason);
    }
    notify(transfer.senderId, QStringLiteral("file.rejected"), payload);

    return ServiceResult::success();
}

ServiceResult FileService::cancel(qint64 userId, qint64 transferId,
                                  const QString& reason)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.senderId != userId && transfer.receiverId != userId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not a participant"));
    }
    if (transfer.status == QLatin1String("cancelled")) {
        return ServiceResult::success();
    }
    if (!activeStatus(transfer.status)) {
        return ServiceResult::failure(
            ErrorCode::TransferState,
            QStringLiteral("transfer cannot be cancelled"));
    }

    updateStatus(transferId, QStringLiteral("cancelled"),
                 reason.isEmpty() ? QString() : reason);
    removeFiles(transfer);

    const qint64 byUin = userId == transfer.senderId ? transfer.senderUin
                                                     : transfer.receiverUin;
    QJsonObject payload{{QStringLiteral("by_uin"), static_cast<double>(byUin)}};
    if (!reason.isEmpty()) {
        payload.insert(QStringLiteral("reason"), reason);
    }
    notifyBoth(transfer, QStringLiteral("file.cancelled"), payload);

    return ServiceResult::success();
}

ServiceResult FileService::status(qint64 userId, qint64 transferId)
{
    Transfer transfer;
    if (!load(transferId, &transfer)) {
        return ServiceResult::failure(ErrorCode::TransferNotFound,
                                      QStringLiteral("transfer not found"));
    }
    if (transfer.senderId != userId && transfer.receiverId != userId) {
        return ServiceResult::failure(ErrorCode::Forbidden,
                                      QStringLiteral("not a participant"));
    }

    return ServiceResult::success(
        QJsonObject{{QStringLiteral("transfer"), transferJson(transfer)}});
}

int FileService::cleanup()
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT id FROM file_transfers "
        "WHERE status IN ('uploading','stored','accepted','downloading')"));
    if (!query.exec()) {
        return 0;
    }

    QList<qint64> ids;
    while (query.next()) {
        ids.append(query.value(0).toLongLong());
    }

    const qint64 now = nowMs();
    int changed = 0;

    for (qint64 id : ids) {
        Transfer transfer;
        if (!load(id, &transfer)) {
            continue;
        }

        if (transfer.status == QLatin1String("uploading")) {
            if (now >= transfer.createdAt + icq::limits::kUploadTtlMs) {
                updateStatus(id, QStringLiteral("failed"),
                             QStringLiteral("upload expired"));
                removeFiles(transfer);
                ++changed;
            }
            continue;
        }

        if (transfer.expiresAt && now >= *transfer.expiresAt) {
            updateStatus(id, QStringLiteral("expired"),
                         QStringLiteral("storage expired"));
            removeFiles(transfer);
            notifyBoth(transfer, QStringLiteral("file.expired"));
            ++changed;
        }
    }

    return changed;
}

} // namespace icq::server
