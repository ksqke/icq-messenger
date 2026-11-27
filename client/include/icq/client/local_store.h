#pragma once

#include <QList>
#include <QSqlDatabase>
#include <QString>

#include "icq/client/types.h"

namespace icq::client {

// Локальный кэш истории диалогов: SQLite в каталоге приложения.
class LocalStore
{
public:
    explicit LocalStore(QString path);
    ~LocalStore();

    LocalStore(const LocalStore&) = delete;
    LocalStore& operator=(const LocalStore&) = delete;

    bool open(QString* error = nullptr);
    void close();
    bool isOpen() const { return m_db.isOpen(); }

    void saveMessage(qint64 peerUin, const ChatMessage& message);
    void saveMessages(qint64 peerUin, const QList<ChatMessage>& messages);

    QList<ChatMessage> loadDialog(qint64 peerUin, int limit = 200) const;

    void markDelivered(qint64 peerUin, qint64 serverId);
    void markRead(qint64 peerUin, qint64 upToServerId);
    void updateFileStatus(qint64 peerUin, qint64 transferId,
                          const QString& status, const QString& localPath = {});

    static QString pathForUser(qint64 uin);

private:
    QString m_path;
    QString m_connectionName;
    QSqlDatabase m_db;
};

} // namespace icq::client
