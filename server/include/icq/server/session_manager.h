#pragma once

#include <QHash>
#include <QList>
#include <QString>

namespace icq::server {

class ClientConnection;

struct Session {
    qint64 userId = 0;
    qint64 uin = 0;
    ClientConnection* connection = nullptr;
    QString status = QStringLiteral("online");
    qint64 connectedAt = 0;
    qint64 lastActivity = 0;
};

class SessionManager
{
public:
    Session* find(qint64 userId);
    const Session* find(qint64 userId) const;

    Session* findByConnection(ClientConnection* connection);

    // Возвращает вытесненное соединение, если у пользователя уже была сессия.
    ClientConnection* add(const Session& session);

    // Удаляет сессию только если она всё ещё принадлежит этому соединению.
    void remove(qint64 userId, ClientConnection* connection);

    bool isOnline(qint64 userId) const;
    QString statusOf(qint64 userId) const;

    QList<Session> sessions() const;
    int count() const;

private:
    QHash<qint64, Session> m_sessions;
};

} // namespace icq::server
