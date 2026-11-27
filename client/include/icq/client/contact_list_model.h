#pragma once

#include <QAbstractListModel>
#include <QList>

#include "icq/client/types.h"

namespace icq::client {

class ContactListModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Roles {
        UinRole = Qt::UserRole + 1,
        NicknameRole,
        AliasRole,
        StatusRole,
        BlockedRole,
        LastSeenRole,
    };

    explicit ContactListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index,
                  int role = Qt::DisplayRole) const override;

    void setContacts(const QList<Contact>& contacts);
    void upsert(const Contact& contact);
    void removeByUin(qint64 uin);

    bool updateStatus(qint64 uin, const QString& status, qint64 lastSeen);
    void setBlocked(qint64 uin, bool blocked);

    Contact contactAt(int row) const;
    int rowOf(qint64 uin) const;
    bool isEmpty() const { return m_contacts.isEmpty(); }

private:
    QList<Contact> m_contacts;
};

} // namespace icq::client
