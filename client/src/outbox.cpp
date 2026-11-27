#include "icq/client/outbox.h"

namespace icq::client {

bool Outbox::enqueue(const Item& item)
{
    if (item.clientMsgId.isEmpty()) {
        return false;
    }
    for (const Item& existing : m_items) {
        if (existing.clientMsgId == item.clientMsgId) {
            return false;
        }
    }
    m_items.append(item);
    return true;
}

QList<Outbox::Item> Outbox::takeAll()
{
    QList<Item> items;
    items.swap(m_items);
    return items;
}

} // namespace icq::client
