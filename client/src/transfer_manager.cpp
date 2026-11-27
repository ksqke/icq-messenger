#include "icq/client/transfer_manager.h"

#include "icq/client/client_link.h"
#include "icq/limits.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QStandardPaths>

#include <algorithm>

namespace icq::client {

namespace {

double idJson(qint64 value)
{
    return static_cast<double>(value);
}

} // namespace

TransferManager::TransferManager(ClientLink& link, QObject* parent)
    : QObject(parent)
    , m_link(link)
{
}

QString TransferManager::downloadDirectory() const
{
    QString base = QStandardPaths::writableLocation(
        QStandardPaths::DownloadLocation);
    if (base.isEmpty()) {
        base = QStandardPaths::writableLocation(
            QStandardPaths::AppDataLocation);
    }
    return QDir(base).filePath(QStringLiteral("icq"));
}

bool TransferManager::sendFile(qint64 toUin, const QString& path,
                               const QString& clientMsgId)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit transferFailed(0, QStringLiteral("не удалось прочитать файл %1: %2")
                                   .arg(path, file.errorString()));
        return false;
    }
    if (file.size() > icq::limits::kMaxFileSize) {
        emit transferFailed(0, QStringLiteral("файл больше %1 МиБ")
                                   .arg(icq::limits::kMaxFileSize
                                        / (1024 * 1024)));
        return false;
    }

    const QByteArray data = file.readAll();
    file.close();

    const QFileInfo info(path);
    Upload upload;
    upload.toUin = toUin;
    upload.path = path;
    upload.clientMsgId = clientMsgId;
    upload.filename = info.fileName();
    upload.data = data;
    upload.sha256 = QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());

    // Чертёж записи появляется только после files.offer, поэтому
    // временно храним её под отрицательным ключом.
    const qint64 pendingKey = --m_pendingCounter;
    m_uploads.insert(pendingKey, upload);

    m_link.request(
        QStringLiteral("files.offer"),
        QJsonObject{
            {QStringLiteral("to_uin"), idJson(toUin)},
            {QStringLiteral("client_msg_id"), clientMsgId},
            {QStringLiteral("filename"), upload.filename},
            {QStringLiteral("size"), idJson(upload.data.size())},
            {QStringLiteral("mime"), QStringLiteral("application/octet-stream")},
            {QStringLiteral("sha256"), upload.sha256}},
        [this, pendingKey](const RpcReply& reply) {
            Upload upload = m_uploads.take(pendingKey);
            if (!reply.ok) {
                emit transferFailed(0, reply.errorMessage);
                return;
            }
            const qint64 transferId = static_cast<qint64>(
                reply.payload.value(QStringLiteral("transfer_id")).toDouble());
            const int chunkSize =
                reply.payload.value(QStringLiteral("chunk_size")).toInt();
            if (transferId <= 0 || chunkSize <= 0) {
                emit transferFailed(0, QStringLiteral("сервер вернул "
                                                      "некорректные данные"));
                return;
            }

            upload.chunkSize = chunkSize;
            m_uploads.insert(transferId, upload);

            emit uploadStarted(transferId, upload.toUin, upload.clientMsgId,
                               upload.filename, upload.data.size());
            startUpload(transferId);
        });

    return true;
}

void TransferManager::startUpload(qint64 transferId)
{
    auto it = m_uploads.find(transferId);
    if (it == m_uploads.end()) {
        return;
    }

    if (it->data.isEmpty()) {
        finishUpload(transferId);
        return;
    }
    sendNextChunk(transferId);
}

void TransferManager::sendNextChunk(qint64 transferId)
{
    auto it = m_uploads.find(transferId);
    if (it == m_uploads.end()) {
        return;
    }

    if (it->sent >= it->data.size()) {
        finishUpload(transferId);
        return;
    }

    const qint64 offset = it->sent;
    const QByteArray chunk =
        it->data.mid(static_cast<int>(offset), it->chunkSize);

    m_link.request(
        QStringLiteral("files.upload_chunk"),
        QJsonObject{
            {QStringLiteral("transfer_id"), idJson(transferId)},
            {QStringLiteral("offset"), idJson(offset)},
            {QStringLiteral("data"), QString::fromLatin1(chunk.toBase64())}},
        [this, transferId, chunkSize = chunk.size()](const RpcReply& reply) {
            if (!reply.ok) {
                failUpload(transferId, reply.errorMessage);
                return;
            }
            auto it = m_uploads.find(transferId);
            if (it == m_uploads.end()) {
                return;
            }
            it->sent += chunkSize;
            emit uploadProgress(transferId, it->sent, it->data.size());
            sendNextChunk(transferId);
        });
}

void TransferManager::finishUpload(qint64 transferId)
{
    auto it = m_uploads.find(transferId);
    if (it == m_uploads.end()) {
        return;
    }
    const QString sha256 = it->sha256;

    m_link.request(
        QStringLiteral("files.upload_complete"),
        QJsonObject{{QStringLiteral("transfer_id"), idJson(transferId)},
                    {QStringLiteral("sha256"), sha256}},
        [this, transferId](const RpcReply& reply) {
            if (!reply.ok) {
                failUpload(transferId, reply.errorMessage);
                return;
            }
            m_uploads.remove(transferId);
            const qint64 serverId = static_cast<qint64>(
                reply.payload.value(QStringLiteral("server_id")).toDouble());
            const qint64 sentAt = static_cast<qint64>(
                reply.payload.value(QStringLiteral("sent_at")).toDouble());
            emit uploadFinished(transferId, serverId, sentAt);
        });
}

void TransferManager::failUpload(qint64 transferId, const QString& message)
{
    m_uploads.remove(transferId);
    emit transferFailed(transferId, message);
}

void TransferManager::download(qint64 transferId, const QString& filename,
                               qint64 size, const QString& sha256)
{
    if (m_downloads.contains(transferId)) {
        return;
    }

    m_link.request(
        QStringLiteral("files.accept"),
        QJsonObject{{QStringLiteral("transfer_id"), idJson(transferId)}},
        [this, transferId, filename, size, sha256](const RpcReply& reply) {
            if (!reply.ok) {
                emit transferFailed(transferId, reply.errorMessage);
                return;
            }

            const QJsonObject payload = reply.payload;
            Download download;
            download.filename = payload.value(QStringLiteral("filename"))
                                    .toString(filename);
            download.size = static_cast<qint64>(
                payload.value(QStringLiteral("size")).toDouble(size));
            download.sha256 = payload.value(QStringLiteral("sha256"))
                                  .toString(sha256);

            QString directory = downloadDirectory();
            if (!QDir().mkpath(directory)) {
                // Каталог загрузок может быть недоступен: уходим в AppData.
                directory = QDir(QStandardPaths::writableLocation(
                                     QStandardPaths::AppDataLocation))
                                .filePath(QStringLiteral("downloads"));
                if (!QDir().mkpath(directory)) {
                    emit transferFailed(
                        transferId,
                        QStringLiteral("не удалось создать каталог для файлов"));
                    return;
                }
            }

            download.tempPath =
                QDir(directory).filePath(QStringLiteral(".%1.part")
                                             .arg(transferId));
            download.finalPath =
                QDir(directory).filePath(download.filename);

            auto* file = new QFile(download.tempPath, this);
            if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                emit transferFailed(transferId,
                                    QStringLiteral("не удалось открыть %1")
                                        .arg(download.tempPath));
                delete file;
                return;
            }
            download.file = file;

            m_downloads.insert(transferId, download);
            emit downloadStarted(transferId, download.filename, download.size);
            requestNextChunk(transferId);
        });
}

void TransferManager::requestNextChunk(qint64 transferId)
{
    auto it = m_downloads.find(transferId);
    if (it == m_downloads.end()) {
        return;
    }

    m_link.request(
        QStringLiteral("files.download_chunk"),
        QJsonObject{
            {QStringLiteral("transfer_id"), idJson(transferId)},
            {QStringLiteral("offset"), idJson(it->received)},
            {QStringLiteral("max_len"),
             idJson(icq::limits::kFileChunkSize)}},
        [this, transferId](const RpcReply& reply) {
            auto it = m_downloads.find(transferId);
            if (it == m_downloads.end()) {
                return;
            }
            if (!reply.ok) {
                failDownload(transferId, reply.errorMessage);
                return;
            }

            const QByteArray chunk = QByteArray::fromBase64(
                reply.payload.value(QStringLiteral("data"))
                    .toString()
                    .toLatin1());

            if (!chunk.isEmpty()
                && it->file->write(chunk) != chunk.size()) {
                failDownload(transferId,
                             QStringLiteral("ошибка записи файла"));
                return;
            }
            it->received += chunk.size();
            emit downloadProgress(transferId, it->received, it->size);

            if (reply.payload.value(QStringLiteral("eof")).toBool()) {
                completeDownload(transferId);
                return;
            }
            requestNextChunk(transferId);
        });
}

void TransferManager::completeDownload(qint64 transferId)
{
    auto it = m_downloads.find(transferId);
    if (it == m_downloads.end()) {
        return;
    }

    it->file->flush();
    it->file->close();

    QFile check(it->tempPath);
    if (!check.open(QIODevice::ReadOnly)) {
        failDownload(transferId, QStringLiteral("не удалось проверить файл"));
        return;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&check);
    check.close();
    const QString actual = QString::fromLatin1(hash.result().toHex());
    if (actual.compare(it->sha256, Qt::CaseInsensitive) != 0) {
        failDownload(transferId, QStringLiteral("контрольная сумма не совпала"));
        return;
    }

    const QString sha256 = it->sha256;
    const qint64 received = it->received;

    m_link.request(
        QStringLiteral("files.download_complete"),
        QJsonObject{{QStringLiteral("transfer_id"), idJson(transferId)},
                    {QStringLiteral("sha256"), sha256}},
        [this, transferId, received](const RpcReply& reply) {
            auto it = m_downloads.find(transferId);
            if (it == m_downloads.end()) {
                return;
            }
            if (!reply.ok) {
                failDownload(transferId, reply.errorMessage);
                return;
            }

            // Не перезаписываем существующие файлы.
            QString finalPath = it->finalPath;
            if (QFileInfo::exists(finalPath)) {
                const QFileInfo info(finalPath);
                const QString base = info.completeBaseName();
                const QString suffix =
                    info.suffix().isEmpty() ? QString()
                                            : QLatin1Char('.') + info.suffix();
                int counter = 1;
                do {
                    finalPath = info.dir().filePath(
                        QStringLiteral("%1 (%2)%3").arg(base)
                            .arg(counter++)
                            .arg(suffix));
                } while (QFileInfo::exists(finalPath));
            }

            QFile::remove(finalPath);
            if (!QFile::rename(it->tempPath, finalPath)) {
                failDownload(transferId,
                             QStringLiteral("не удалось сохранить файл"));
                return;
            }

            QFile::setPermissions(finalPath, QFileDevice::ReadOwner
                                                 | QFileDevice::WriteOwner);
            it->file->deleteLater();
            m_downloads.erase(it);
            Q_UNUSED(received);
            emit downloadFinished(transferId, finalPath);
        });
}

void TransferManager::failDownload(qint64 transferId, const QString& message)
{
    auto it = m_downloads.find(transferId);
    if (it != m_downloads.end()) {
        if (it->file) {
            it->file->close();
            it->file->remove();
            it->file->deleteLater();
        }
        m_downloads.erase(it);
    }
    emit transferFailed(transferId, message);
}

void TransferManager::reject(qint64 transferId)
{
    m_link.request(
        QStringLiteral("files.reject"),
        QJsonObject{{QStringLiteral("transfer_id"), idJson(transferId)}},
        [this, transferId](const RpcReply& reply) {
            if (!reply.ok) {
                emit transferFailed(transferId, reply.errorMessage);
            }
        });
}

} // namespace icq::client
