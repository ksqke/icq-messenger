#include "icq/server/auth_service.h"
#include "icq/server/config.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/dispatcher.h"
#include "icq/server/file_service.h"
#include "icq/server/message_service.h"
#include "icq/server/presence_service.h"
#include "icq/server/server.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>

using namespace icq::server;

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("icq-server"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("ICQ-like messenger server"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption configOption(
        QStringList{QStringLiteral("c"), QStringLiteral("config")},
        QStringLiteral("Path to JSON config file"),
        QStringLiteral("path"));
    const QCommandLineOption portOption(
        QStringList{QStringLiteral("p"), QStringLiteral("port")},
        QStringLiteral("TCP port (overrides config)"),
        QStringLiteral("port"));
    const QCommandLineOption dbOption(
        QStringList{QStringLiteral("d"), QStringLiteral("db")},
        QStringLiteral("SQLite database path (overrides config)"),
        QStringLiteral("path"));

    parser.addOption(configOption);
    parser.addOption(portOption);
    parser.addOption(dbOption);
    parser.process(app);

    ServerConfig config = ServerConfig::defaults();
    QString error;

    if (parser.isSet(configOption)) {
        const auto loaded =
            ServerConfig::fromFile(parser.value(configOption), &error);
        if (!loaded) {
            qCritical().noquote() << error;
            return 1;
        }
        config = *loaded;
    }

    if (parser.isSet(portOption)) {
        bool ok = false;
        const uint port = parser.value(portOption).toUInt(&ok);
        if (!ok || port == 0 || port > 65535) {
            qCritical().noquote() << "invalid port:" << parser.value(portOption);
            return 1;
        }
        config.port = static_cast<quint16>(port);
    }

    if (parser.isSet(dbOption)) {
        config.databasePath = parser.value(dbOption);
    }

    Database database;
    if (!database.open(config.databasePath, &error)) {
        qCritical().noquote() << error;
        return 1;
    }
    if (!database.migrate(&error)) {
        qCritical().noquote() << error;
        return 1;
    }

    SessionManager sessions;
    UserRepository users(database);
    ContactService contacts(database, sessions, users);
    PresenceService presence(sessions, database, contacts, users);
    MessageService messages(database, sessions, users, contacts);
    FileService files(database, sessions, users, contacts, messages,
                      config.filesRoot);
    if (!files.initialize(&error)) {
        qCritical().noquote() << error;
        return 1;
    }

    AuthService auth(database, sessions, contacts, presence);
    Dispatcher dispatcher(auth, users, contacts, presence, messages, files);
    Server server(config, database, sessions, auth, presence, files,
                  dispatcher);

    if (!server.start(&error)) {
        qCritical().noquote() << error;
        return 1;
    }

    qInfo().noquote()
        << "icq server listening on"
        << QStringLiteral("%1:%2").arg(config.host).arg(server.port())
        << "(TCP)";

    return app.exec();
}
