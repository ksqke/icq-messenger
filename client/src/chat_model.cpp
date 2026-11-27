#include "icq/client/chat_model.h"

#include <QDateTime>
#include <QFont>
#include <QTimeZone>

namespace icq::client {

namespace {

QString humanSize(qint64 bytes)
{
    const double value = static_cast<double>(bytes);
    if (bytes < 1024) {
        return QStringLiteral("%1 Б").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 КиБ").arg(value / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 МиБ").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
}

QString timeText(qint64 sentAt)
{
    if (sentAt <= 0) {
        return {};
    }
    return QDateTime::fromMSecsSinceEpoch(sentAt, QTimeZone::UTC)
        .toLocalTime()
        .time()
        .toString(QStringLiteral("HH:mm"));
}

QString fileStatusText(const FileInfo& file)
{
    if (file.status == QLatin1String("uploading")) {
        if (file.size > 0) {
            return QStringLiteral("отправка %1%")
                .arg(file.progress * 100 / file.size);
        }
        return QStringLiteral("отправка…");
    }
    if (file.status == QLatin1String("downloading")) {
        if (file.size > 0) {
            return QStringLiteral("скачивание %1%")
                .arg(file.progress * 100 / file.size);
        }
        return QStringLiteral("скачивание…");
    }
    if (file.status == QLatin1String("stored")) {
        return QStringLiteral("на сервере");
    }
    if (file.status == QLatin1String("accepted")) {
        return QStringLiteral("принят");
    }
    if (file.status == QLatin1String("completed")) {
        return QStringLiteral("получен");
    }
    if (file.status == QLatin1String("rejected")) {
        return QStringLiteral("отклонён");
    }
    if (file.status == QLatin1String("cancelled")) {
        return QStringLiteral("отменён");
    }
    if (file.status == QLatin1String("failed")) {
        return file.error.isEmpty() ? QStringLiteral("ошибка")
                                    : QStringLiteral("ошибка: %1").arg(file.error);
    }
    if (file.status == QLatin1String("expired")) {
        return QStringLiteral("истёк срок хранения");
    }
    return file.status;
}

} // namespace

ChatModel::ChatModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int ChatModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_messages.size());
}

QVariant ChatModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0
        || index.row() >= m_messages.size()) {
        return {};
    }

    const ChatMessage& message = m_messages.at(index.row());

    switch (role) {
    case Qt::DisplayRole: {
        if (message.isFile) {
            return QStringLiteral("%1 (%2) — %3")
                .arg(message.file.filename, humanSize(message.file.size),
                     fileStatusText(message.file));
        }
        return message.body;
    }
    case Qt::ToolTipRole:
        return message.isFile
            ? QStringLiteral("%1\n%2").arg(message.file.filename,
                                           timeText(message.sentAt))
            : timeText(message.sentAt);
    case ServerIdRole:
        return QVariant::fromValue(message.serverId);
    case ClientMsgIdRole:
        return message.clientMsgId;
    case FromUinRole:
        return QVariant::fromValue(message.fromUin);
    case ToUinRole:
        return QVariant::fromValue(message.toUin);
    case BodyRole:
        return message.body;
    case IsFileRole:
        return message.isFile;
    case SentAtRole:
        return QVariant::fromValue(message.sentAt);
    case DeliveredRole:
        return message.delivered;
    case ReadRole:
        return message.read;
    case TransferIdRole:
        return QVariant::fromValue(message.file.transferId);
    case FileStatusRole:
        return message.file.status;
    case FileNameRole:
        return message.file.filename;
    case FileSizeRole:
        return QVariant::fromValue(message.file.size);
    case FileProgressRole:
        return QVariant::fromValue(message.file.progress);
    default:
        return {};
    }
}

int ChatModel::append(const ChatMessage& message)
{
    const int row = static_cast<int>(m_messages.size());
    beginInsertRows({}, row, row);
    m_messages.append(message);
    endInsertRows();
    return row;
}

int ChatModel::rowOfClientId(const QString& clientMsgId) const
{
    if (clientMsgId.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages.at(i).clientMsgId == clientMsgId) {
            return i;
        }
    }
    return -1;
}

int ChatModel::rowOfServerId(qint64 serverId) const
{
    if (serverId <= 0) {
        return -1;
    }
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages.at(i).serverId == serverId) {
            return i;
        }
    }
    return -1;
}

int ChatModel::rowOfTransfer(qint64 transferId) const
{
    if (transferId <= 0) {
        return -1;
    }
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages.at(i).isFile
            && m_messages.at(i).file.transferId == transferId) {
            return i;
        }
    }
    return -1;
}

ChatMessage ChatModel::at(int row) const
{
    if (row < 0 || row >= m_messages.size()) {
        return {};
    }
    return m_messages.at(row);
}

void ChatModel::setServerId(const QString& clientMsgId, qint64 serverId,
                            qint64 sentAt)
{
    const int row = rowOfClientId(clientMsgId);
    if (row < 0) {
        return;
    }
    m_messages[row].serverId = serverId;
    if (sentAt > 0) {
        m_messages[row].sentAt = sentAt;
    }
    touch(row);
}

void ChatModel::setDelivered(qint64 serverId)
{
    const int row = rowOfServerId(serverId);
    if (row < 0) {
        return;
    }
    m_messages[row].delivered = true;
    touch(row);
}

void ChatModel::markRead(qint64 upToServerId)
{
    bool changed = false;
    for (int i = 0; i < m_messages.size(); ++i) {
        ChatMessage& message = m_messages[i];
        if (message.serverId > 0 && message.serverId <= upToServerId
            && !message.read) {
            message.read = true;
            message.delivered = true;
            changed = true;
        }
    }
    if (changed) {
        emit dataChanged(index(0, 0),
                         index(static_cast<int>(m_messages.size()) - 1, 0));
    }
}

void ChatModel::setFileStatus(qint64 transferId, const QString& status)
{
    const int row = rowOfTransfer(transferId);
    if (row < 0) {
        return;
    }
    m_messages[row].file.status = status;
    touch(row);
}

void ChatModel::setFileTransferId(const QString& clientMsgId,
                                  qint64 transferId)
{
    const int row = rowOfClientId(clientMsgId);
    if (row < 0) {
        return;
    }
    m_messages[row].file.transferId = transferId;
    touch(row);
}

void ChatModel::setFileProgress(qint64 transferId, qint64 progress)
{
    const int row = rowOfTransfer(transferId);
    if (row < 0) {
        return;
    }
    m_messages[row].file.progress = progress;
    touch(row);
}

void ChatModel::setFileLocalPath(qint64 transferId, const QString& path)
{
    const int row = rowOfTransfer(transferId);
    if (row < 0) {
        return;
    }
    m_messages[row].file.localPath = path;
    touch(row);
}

void ChatModel::setFileError(qint64 transferId, const QString& error)
{
    const int row = rowOfTransfer(transferId);
    if (row < 0) {
        return;
    }
    m_messages[row].file.error = error;
    touch(row);
}

void ChatModel::touch(int row)
{
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed);
}

} // namespace icq::client
