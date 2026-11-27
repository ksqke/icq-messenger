#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

#include "icq/server/service_result.h"

namespace icq::server {

class ContactService;
class Database;
class MessageService;
class SessionManager;
class UserRepository;

class FileService
{
public:
    FileService(Database& db, SessionManager& sessions, UserRepository& users,
                ContactService& contacts, MessageService& messages,
                QString filesRoot);

    // Создаёт каталоги хранилища и восстанавливает состояние после рестарта.
    bool initialize(QString* error = nullptr);

    ServiceResult offer(qint64 senderId, qint64 toUin,
                        const QString& clientMsgId, const QString& filename,
                        qint64 size, const QString& mime, const QString& sha256);
    ServiceResult uploadChunk(qint64 senderId, qint64 transferId,
                              qint64 offset, const QByteArray& data);
    ServiceResult uploadComplete(qint64 senderId, qint64 transferId,
                                 const QString& sha256);

    ServiceResult accept(qint64 receiverId, qint64 transferId);
    ServiceResult downloadChunk(qint64 receiverId, qint64 transferId,
                                qint64 offset, int maxLen);
    ServiceResult downloadComplete(qint64 receiverId, qint64 transferId,
                                   const QString& sha256);
    ServiceResult reject(qint64 receiverId, qint64 transferId,
                         const QString& reason);
    ServiceResult cancel(qint64 userId, qint64 transferId,
                         const QString& reason);
    ServiceResult status(qint64 userId, qint64 transferId);

    // Помечает истёкшие передачи, удаляет файлы. Возвращает число изменённых.
    int cleanup();

private:
    struct Transfer;

    bool load(qint64 transferId, Transfer* transfer) const;
    bool updateStatus(qint64 transferId, const QString& status,
                      const QString& error = {});
    void notify(qint64 userId, const QString& event,
                const QJsonObject& payload);
    void notifyBoth(const Transfer& transfer, const QString& event,
                    const QJsonObject& extra = {});
    QJsonObject transferJson(const Transfer& transfer) const;
    void removeFiles(const Transfer& transfer);
    qint64 activeBytes(qint64 senderId, qint64 excludeId = 0) const;
    qint64 globalActiveBytes(qint64 excludeId = 0) const;

    QString tempPath(qint64 transferId) const;
    QString finalPath(qint64 transferId) const;

    Database& m_db;
    SessionManager& m_sessions;
    UserRepository& m_users;
    ContactService& m_contacts;
    MessageService& m_messages;
    QString m_filesRoot;
};

} // namespace icq::server
