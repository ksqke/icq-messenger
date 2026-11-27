#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

#include "icq/server/service_result.h"

namespace icq::server {

class ContactService;
class Database;
class SessionManager;
class UserRepository;

class MessageService
{
public:
    MessageService(Database& db, SessionManager& sessions,
                   UserRepository& users, ContactService& contacts);

    ServiceResult send(qint64 senderId, qint64 toUin,
                       const QString& clientMsgId, const QString& body);

    // Создаёт файловое сообщение после успешной загрузки (или возвращает
    // существующее для этой передачи) и доставляет message.new получателю.
    ServiceResult createFileMessage(qint64 senderId, qint64 receiverId,
                                    const QString& clientMsgId, qint64 fileId,
                                    qint64 sentAt);

    ServiceResult offline(qint64 userId, std::optional<qint64> afterId,
                          int limit);
    ServiceResult history(qint64 userId, qint64 peerUin,
                          std::optional<qint64> beforeId, int limit);

    ServiceResult delivered(qint64 userId, const QList<qint64>& serverIds);
    ServiceResult read(qint64 userId, qint64 peerUin,
                       qint64 upToServerId);

private:
    QJsonObject fetchMessage(qint64 serverId) const;

    Database& m_db;
    SessionManager& m_sessions;
    UserRepository& m_users;
    ContactService& m_contacts;
};

} // namespace icq::server
