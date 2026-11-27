#pragma once

#include <QList>
#include <QString>

namespace icq::client {

// Сообщения и файлы, которые не удалось отправить из-за обрыва связи.
// Идемпотентность обеспечивает client_msg_id: сервер вернёт тот же server_id.
class Outbox
{
public:
    struct Item {
        qint64 peerUin = 0;
        QString clientMsgId;
        QString body;
        QString filePath;
        bool isFile = false;
    };

    // Возвращает false, если элемент с таким client_msg_id уже в очереди.
    bool enqueue(const Item& item);

    QList<Item> takeAll();
    const QList<Item>& items() const { return m_items; }
    int size() const { return static_cast<int>(m_items.size()); }
    bool isEmpty() const { return m_items.isEmpty(); }
    void clear() { m_items.clear(); }

private:
    QList<Item> m_items;
};

} // namespace icq::client
