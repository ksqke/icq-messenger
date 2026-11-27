#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include "icq/client/types.h"

class QFile;

namespace icq::client {

class ClientLink;

// Загрузка и скачивание файлов через files.* методы сервера.
class TransferManager : public QObject
{
    Q_OBJECT

public:
    explicit TransferManager(ClientLink& link, QObject* parent = nullptr);

    // Начинает отправку файла в чат. Возвращает false, если файл не читается.
    bool sendFile(qint64 toUin, const QString& path,
                  const QString& clientMsgId);

    void download(qint64 transferId, const QString& filename, qint64 size,
                  const QString& sha256);
    void reject(qint64 transferId);

    QString downloadDirectory() const;

signals:
    void uploadStarted(qint64 transferId, qint64 toUin,
                       const QString& clientMsgId, const QString& filename,
                       qint64 size);
    void uploadProgress(qint64 transferId, qint64 sent, qint64 total);
    void uploadFinished(qint64 transferId, qint64 serverId, qint64 sentAt);
    void downloadStarted(qint64 transferId, const QString& filename,
                         qint64 size);
    void downloadProgress(qint64 transferId, qint64 received, qint64 total);
    void downloadFinished(qint64 transferId, const QString& path);
    void transferFailed(qint64 transferId, const QString& message);

private:
    struct Upload {
        qint64 toUin = 0;
        QString path;
        QString clientMsgId;
        QString filename;
        QByteArray data;
        QString sha256;
        qint64 sent = 0;
        int chunkSize = 0;
    };

    struct Download {
        QString filename;
        QString sha256;
        qint64 size = 0;
        QString tempPath;
        QString finalPath;
        QFile* file = nullptr;
        qint64 received = 0;
    };

    void startUpload(qint64 transferId);
    void sendNextChunk(qint64 transferId);
    void finishUpload(qint64 transferId);
    void failUpload(qint64 transferId, const QString& message);

    void requestNextChunk(qint64 transferId);
    void completeDownload(qint64 transferId);
    void failDownload(qint64 transferId, const QString& message);

    ClientLink& m_link;
    QHash<qint64, Upload> m_uploads;
    QHash<qint64, Download> m_downloads;
    qint64 m_pendingCounter = 0;
};

} // namespace icq::client
