#pragma once

#include <QString>

namespace icq::client {

struct Contact {
    qint64 uin = 0;
    QString nickname;
    QString alias;
    QString status = QStringLiteral("offline");
    qint64 lastSeen = 0;
    bool blocked = false;

    QString displayName() const
    {
        return alias.isEmpty() ? nickname : alias;
    }
};

struct FileInfo {
    qint64 transferId = 0;
    QString filename;
    qint64 size = 0;
    QString mime;
    QString sha256;
    QString status;
    qint64 progress = 0;
    QString localPath;
    QString error;
};

struct ChatMessage {
    qint64 serverId = 0;
    QString clientMsgId;
    qint64 fromUin = 0;
    qint64 toUin = 0;
    QString body;
    bool isFile = false;
    qint64 sentAt = 0;
    bool delivered = false;
    bool read = false;
    FileInfo file;
};

} // namespace icq::client
