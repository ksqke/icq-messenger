#include "icq/client/contact_list_model.h"

#include <QBrush>
#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QTime>

namespace icq::client {

namespace {

QColor statusColor(const QString& status)
{
    if (status == QLatin1String("online")) {
        return QColor(0x2e, 0xa0, 0x43);
    }
    if (status == QLatin1String("away")) {
        return QColor(0xe0, 0xa8, 0x00);
    }
    if (status == QLatin1String("dnd")) {
        return QColor(0xd0, 0x3a, 0x2f);
    }
    return QColor(0x9a, 0xa0, 0xa6);
}

QIcon statusIcon(const QString& status, bool blocked)
{
    QPixmap pixmap(12, 12);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(blocked ? QColor(0x6b, 0x6b, 0x6b) : statusColor(status));
    painter.drawEllipse(1, 1, 10, 10);
    painter.end();

    return QIcon(pixmap);
}

QString statusText(const QString& status, bool blocked)
{
    if (blocked) {
        return QStringLiteral("заблокирован");
    }
    if (status == QLatin1String("online")) {
        return QStringLiteral("в сети");
    }
    if (status == QLatin1String("away")) {
        return QStringLiteral("отошёл");
    }
    if (status == QLatin1String("dnd")) {
        return QStringLiteral("не беспокоить");
    }
    return QStringLiteral("не в сети");
}

QString lastSeenText(qint64 lastSeen)
{
    if (lastSeen <= 0) {
        return {};
    }
    const QDateTime moment =
        QDateTime::fromMSecsSinceEpoch(lastSeen, QTimeZone::UTC).toLocalTime();
    if (!moment.isValid()) {
        return {};
    }
    if (moment.date() == QDate::currentDate()) {
        return QStringLiteral("был(а) в %1")
            .arg(moment.time().toString(QStringLiteral("HH:mm")));
    }
    return QStringLiteral("был(а) %1")
        .arg(moment.toString(QStringLiteral("dd.MM.yyyy HH:mm")));
}

} // namespace

ContactListModel::ContactListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int ContactListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_contacts.size());
}

QVariant ContactListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0
        || index.row() >= m_contacts.size()) {
        return {};
    }

    const Contact& contact = m_contacts.at(index.row());

    switch (role) {
    case Qt::DisplayRole: {
        QString label = contact.displayName();
        if (contact.blocked) {
            label += QStringLiteral("  (заблокирован)");
        }
        return label;
    }
    case Qt::ToolTipRole: {
        QString tip = QStringLiteral("%1\nUIN %2\n%3")
                          .arg(contact.nickname)
                          .arg(contact.uin)
                          .arg(statusText(contact.status, contact.blocked));
        const QString seen = lastSeenText(contact.lastSeen);
        if (!seen.isEmpty() && contact.status == QLatin1String("offline")) {
            tip += QStringLiteral("\n") + seen;
        }
        return tip;
    }
    case Qt::DecorationRole:
        return statusIcon(contact.status, contact.blocked);
    case Qt::ForegroundRole:
        if (contact.blocked) {
            return QBrush(QColor(0x80, 0x80, 0x80));
        }
        if (contact.status == QLatin1String("offline")) {
            return QBrush(QColor(0x60, 0x60, 0x60));
        }
        return {};
    case UinRole:
        return QVariant::fromValue(contact.uin);
    case NicknameRole:
        return contact.nickname;
    case AliasRole:
        return contact.alias;
    case StatusRole:
        return contact.status;
    case BlockedRole:
        return contact.blocked;
    case LastSeenRole:
        return QVariant::fromValue(contact.lastSeen);
    default:
        return {};
    }
}

void ContactListModel::setContacts(const QList<Contact>& contacts)
{
    beginResetModel();
    m_contacts = contacts;
    endResetModel();
}

void ContactListModel::upsert(const Contact& contact)
{
    const int row = rowOf(contact.uin);
    if (row >= 0) {
        m_contacts[row] = contact;
        const QModelIndex changed = index(row, 0);
        emit dataChanged(changed, changed);
        return;
    }

    const int newRow = static_cast<int>(m_contacts.size());
    beginInsertRows({}, newRow, newRow);
    m_contacts.append(contact);
    endInsertRows();
}

void ContactListModel::removeByUin(qint64 uin)
{
    const int row = rowOf(uin);
    if (row < 0) {
        return;
    }
    beginRemoveRows({}, row, row);
    m_contacts.removeAt(row);
    endRemoveRows();
}

bool ContactListModel::updateStatus(qint64 uin, const QString& status,
                                    qint64 lastSeen)
{
    const int row = rowOf(uin);
    if (row < 0) {
        return false;
    }
    m_contacts[row].status = status;
    if (lastSeen > 0) {
        m_contacts[row].lastSeen = lastSeen;
    }
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed);
    return true;
}

void ContactListModel::setBlocked(qint64 uin, bool blocked)
{
    const int row = rowOf(uin);
    if (row < 0) {
        return;
    }
    m_contacts[row].blocked = blocked;
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed);
}

Contact ContactListModel::contactAt(int row) const
{
    if (row < 0 || row >= m_contacts.size()) {
        return {};
    }
    return m_contacts.at(row);
}

int ContactListModel::rowOf(qint64 uin) const
{
    for (int i = 0; i < m_contacts.size(); ++i) {
        if (m_contacts.at(i).uin == uin) {
            return i;
        }
    }
    return -1;
}

} // namespace icq::client
