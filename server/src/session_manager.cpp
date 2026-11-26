#include "icq/server/session_manager.h"

namespace icq::server {

Session* SessionManager::find(qint64 userId)
{
    const auto it = m_sessions.find(userId);
    return it == m_sessions.end() ? nullptr : &it.value();
}

const Session* SessionManager::find(qint64 userId) const
{
    const auto it = m_sessions.constFind(userId);
    return it == m_sessions.constEnd() ? nullptr : &it.value();
}

Session* SessionManager::findByConnection(ClientConnection* connection)
{
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if (it->connection == connection) {
            return &it.value();
        }
    }
    return nullptr;
}

ClientConnection* SessionManager::add(const Session& session)
{
    ClientConnection* replaced = nullptr;

    const auto it = m_sessions.find(session.userId);
    if (it != m_sessions.end()) {
        replaced = it->connection;
        if (replaced == session.connection) {
            replaced = nullptr;
        }
    }

    m_sessions.insert(session.userId, session);
    return replaced;
}

void SessionManager::remove(qint64 userId, ClientConnection* connection)
{
    const auto it = m_sessions.find(userId);
    if (it != m_sessions.end() && it->connection == connection) {
        m_sessions.erase(it);
    }
}

bool SessionManager::isOnline(qint64 userId) const
{
    return m_sessions.contains(userId);
}

QString SessionManager::statusOf(qint64 userId) const
{
    const Session* session = find(userId);
    return session ? session->status : QStringLiteral("offline");
}

QList<Session> SessionManager::sessions() const
{
    return m_sessions.values();
}

int SessionManager::count() const
{
    return m_sessions.size();
}

} // namespace icq::server
