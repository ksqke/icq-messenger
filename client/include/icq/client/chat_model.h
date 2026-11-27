#pragma once

#include <QAbstractListModel>
#include <QList>

#include "icq/client/types.h"

namespace icq::client {

class ChatModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        ServerIdRole = Qt::UserRole + 1,
        ClientMsgIdRole,
        FromUinRole,
        ToUinRole,
        BodyRole,
        IsFileRole,
        SentAtRole,
        DeliveredRole,
        ReadRole,
        TransferIdRole,
        FileStatusRole,
        FileNameRole,
        FileSizeRole,
        FileProgressRole,
    };

    explicit ChatModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index,
                  int role = Qt::DisplayRole) const override;

    // Возвращает строку, в которую попало сообщение.
    int append(const ChatMessage& message);

    int rowOfClientId(const QString& clientMsgId) const;
    int rowOfServerId(qint64 serverId) const;
    int rowOfTransfer(qint64 transferId) const;

    ChatMessage at(int row) const;
    int count() const { return static_cast<int>(m_messages.size()); }

    void setServerId(const QString& clientMsgId, qint64 serverId, qint64 sentAt);
    void setDelivered(qint64 serverId);
    void markRead(qint64 upToServerId);

    void setFileStatus(qint64 transferId, const QString& status);
    void setFileTransferId(const QString& clientMsgId, qint64 transferId);
    void setFileProgress(qint64 transferId, qint64 progress);
    void setFileLocalPath(qint64 transferId, const QString& path);
    void setFileError(qint64 transferId, const QString& error);

private:
    void touch(int row);

    QList<ChatMessage> m_messages;
};

} // namespace icq::client
