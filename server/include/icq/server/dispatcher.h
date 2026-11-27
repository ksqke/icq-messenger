#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

namespace icq::server {

class AuthService;
class ClientConnection;
class ContactService;
class FileService;
class MessageService;
class PresenceService;
class UserRepository;

class Dispatcher : public QObject
{
    Q_OBJECT

public:
    Dispatcher(AuthService& auth, UserRepository& users,
               ContactService& contacts, PresenceService& presence,
               MessageService& messages, FileService& files,
               QObject* parent = nullptr);

    void dispatch(ClientConnection* connection, const QJsonObject& frame);

private:
    void handleRequest(ClientConnection* connection, quint64 id,
                       const QString& method, const QJsonObject& payload);

    AuthService& m_auth;
    UserRepository& m_users;
    ContactService& m_contacts;
    PresenceService& m_presence;
    MessageService& m_messages;
    FileService& m_files;
};

} // namespace icq::server
