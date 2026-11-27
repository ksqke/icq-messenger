#include <QtTest>

#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>

#include "icq/client/client_link.h"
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

using icq::client::ClientLink;
using icq::client::RpcReply;
using icq::server::AuthService;
using icq::server::ContactService;
using icq::server::Database;
using icq::server::Dispatcher;
using icq::server::FileService;
using icq::server::MessageService;
using icq::server::PresenceService;
using icq::server::Server;
using icq::server::ServerConfig;
using icq::server::SessionManager;
using icq::server::UserRepository;

namespace {

struct CallState {
    RpcReply reply;
    bool done = false;
    QEventLoop loop;
    QTimer timer;
};

RpcReply call(ClientLink& link, const QString& method,
              const QJsonObject& payload = {}, int timeoutMs = 5'000)
{
    // Состояние живёт в куче: поздний колбэк не должен трогать стек.
    auto state = std::make_shared<CallState>();
    state->timer.setSingleShot(true);
    QObject::connect(&state->timer, &QTimer::timeout, &state->loop,
                     &QEventLoop::quit);

    link.request(method, payload, [state](const RpcReply& reply) {
        state->reply = reply;
        state->done = true;
        state->loop.quit();
    });

    state->timer.start(timeoutMs);
    if (!state->done) {
        state->loop.exec();
    }
    if (!state->done) {
        state->reply.ok = false;
        state->reply.errorCode = QStringLiteral("TEST_TIMEOUT");
        state->reply.errorMessage =
            QStringLiteral("no reply to %1").arg(method);
    }
    return state->reply;
}

QJsonObject loginPayload(qint64 uin, const QString& password)
{
    return QJsonObject{{QStringLiteral("uin"), static_cast<double>(uin)},
                       {QStringLiteral("password"), password}};
}

} // namespace

class ClientLinkTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void registerLoginAndPing();
    void receivesMessageEvent();
    void sessionReplacedEvent();
    void requestFailsWhenDisconnected();

private:
    QJsonObject registerUser(ClientLink& link, const QString& nickname,
                             const QString& password);
    qint64 login(ClientLink& link, qint64 uin, const QString& password);

    QTemporaryDir m_dir;
    Database* m_db = nullptr;
    std::unique_ptr<Server> m_server;
    quint16 m_port = 0;
};

void ClientLinkTest::initTestCase()
{
    QVERIFY(m_dir.isValid());

    QString error;
    ServerConfig config = ServerConfig::defaults();
    config.host = QStringLiteral("127.0.0.1");
    config.port = 0;
    config.databasePath = m_dir.filePath(QStringLiteral("test.db"));
    config.filesRoot = m_dir.filePath(QStringLiteral("files"));
    config.maxConnections = 10;

    m_db = new Database;
    QVERIFY2(m_db->open(config.databasePath, &error), qPrintable(error));
    QVERIFY2(m_db->migrate(&error), qPrintable(error));

    static SessionManager sessions;
    static UserRepository users(*m_db);
    static ContactService contacts(*m_db, sessions, users);
    static PresenceService presence(sessions, *m_db, contacts, users);
    static MessageService messages(*m_db, sessions, users, contacts);
    static FileService files(*m_db, sessions, users, contacts, messages,
                             config.filesRoot);
    QVERIFY2(files.initialize(&error), qPrintable(error));
    static AuthService auth(*m_db, sessions, contacts, presence, 1000);
    static Dispatcher dispatcher(auth, users, contacts, presence, messages,
                                 files);

    m_server = std::make_unique<Server>(config, *m_db, sessions, auth, presence,
                                        files, dispatcher);
    QVERIFY2(m_server->start(&error), qPrintable(error));
    m_port = m_server->port();
    QVERIFY(m_port != 0);
}

void ClientLinkTest::cleanupTestCase()
{
    if (m_server) {
        m_server->stop();
        m_server.reset();
    }
    delete m_db;
    m_db = nullptr;
}

QJsonObject ClientLinkTest::registerUser(ClientLink& link,
                                         const QString& nickname,
                                         const QString& password)
{
    const RpcReply reply =
        call(link, QStringLiteral("auth.register"),
             QJsonObject{{QStringLiteral("nickname"), nickname},
                         {QStringLiteral("password"), password}});
    if (!reply.ok) {
        qWarning() << "register failed:" << reply.errorCode
                   << reply.errorMessage;
    }
    return reply.payload;
}

qint64 ClientLinkTest::login(ClientLink& link, qint64 uin,
                             const QString& password)
{
    const RpcReply reply =
        call(link, QStringLiteral("auth.login"), loginPayload(uin, password));
    if (!reply.ok) {
        qWarning() << "login failed:" << reply.errorCode << reply.errorMessage;
    }
    return static_cast<qint64>(
        reply.payload.value(QStringLiteral("profile"))
            .toObject()
            .value(QStringLiteral("uin"))
            .toDouble());
}

void ClientLinkTest::registerLoginAndPing()
{
    ClientLink link;
    QSignalSpy connectedSpy(&link, &ClientLink::connected);
    link.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_COMPARE_WITH_TIMEOUT(connectedSpy.count(), 1, 5'000);
    QVERIFY(link.isConnected());

    const QJsonObject registered =
        registerUser(link, QStringLiteral("carol"),
                     QStringLiteral("password789"));
    const qint64 uin = static_cast<qint64>(
        registered.value(QStringLiteral("uin")).toDouble());
    QVERIFY(uin >= 100'000);

    QCOMPARE(login(link, uin, QStringLiteral("password789")), uin);

    const RpcReply ping = call(link, QStringLiteral("system.ping"),
                               QJsonObject{{QStringLiteral("ts"), 42.0}});
    QVERIFY(ping.ok);
    QCOMPARE(ping.payload.value(QStringLiteral("ts")).toInt(), 42);

    const RpcReply logout = call(link, QStringLiteral("auth.logout"));
    QVERIFY(logout.ok);

    link.disconnectFromServer();
}

void ClientLinkTest::receivesMessageEvent()
{
    ClientLink alice;
    ClientLink bob;

    alice.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    bob.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(alice.isConnected());
    QTRY_VERIFY(bob.isConnected());

    const qint64 aliceUin = static_cast<qint64>(
        registerUser(alice, QStringLiteral("alice2"),
                     QStringLiteral("password123"))
            .value(QStringLiteral("uin"))
            .toDouble());
    const qint64 bobUin = static_cast<qint64>(
        registerUser(bob, QStringLiteral("bob2"),
                     QStringLiteral("password456"))
            .value(QStringLiteral("uin"))
            .toDouble());
    QVERIFY(login(alice, aliceUin, QStringLiteral("password123")) > 0);
    QVERIFY(login(bob, bobUin, QStringLiteral("password456")) > 0);

    QSignalSpy bobEvents(&bob, &ClientLink::eventReceived);

    const RpcReply sent = call(
        alice, QStringLiteral("messages.send"),
        QJsonObject{{QStringLiteral("to_uin"), static_cast<double>(bobUin)},
                    {QStringLiteral("client_msg_id"),
                     QStringLiteral("client-link-1")},
                    {QStringLiteral("body"), QStringLiteral("hi bob")}});
    QVERIFY(sent.ok);

    QTRY_VERIFY_WITH_TIMEOUT(!bobEvents.isEmpty(), 5'000);
    QString eventName;
    QJsonObject eventPayload;
    for (const QList<QVariant>& args : bobEvents) {
        if (args.size() >= 2 && args.at(0).toString()
                == QLatin1String("message.new")) {
            eventName = args.at(0).toString();
            eventPayload = args.at(1).toJsonObject();
            break;
        }
    }
    QCOMPARE(eventName, QStringLiteral("message.new"));
    const QJsonObject message =
        eventPayload.value(QStringLiteral("message")).toObject();
    QCOMPARE(message.value(QStringLiteral("body")).toString(),
             QStringLiteral("hi bob"));
    QCOMPARE(static_cast<qint64>(
                 message.value(QStringLiteral("from_uin")).toDouble()),
             aliceUin);

    // Подтверждение доставки порождает событие у отправителя.
    QSignalSpy aliceEvents(&alice, &ClientLink::eventReceived);
    const qint64 serverId = static_cast<qint64>(
        message.value(QStringLiteral("server_id")).toDouble());
    QVERIFY(call(bob, QStringLiteral("messages.delivered"),
                 QJsonObject{{QStringLiteral("server_ids"),
                              QJsonArray{static_cast<double>(serverId)}}})
                .ok);

    QTRY_VERIFY_WITH_TIMEOUT(!aliceEvents.isEmpty(), 5'000);
    bool deliveredSeen = false;
    for (const QList<QVariant>& args : aliceEvents) {
        if (args.size() >= 2
            && args.at(0).toString() == QLatin1String("message.delivered")) {
            deliveredSeen = true;
        }
    }
    QVERIFY(deliveredSeen);

    call(alice, QStringLiteral("auth.logout"));
    call(bob, QStringLiteral("auth.logout"));
    alice.disconnectFromServer();
    bob.disconnectFromServer();
}

void ClientLinkTest::sessionReplacedEvent()
{
    ClientLink first;
    first.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(first.isConnected());

    const qint64 uin = static_cast<qint64>(
        registerUser(first, QStringLiteral("dave"),
                     QStringLiteral("password000"))
            .value(QStringLiteral("uin"))
            .toDouble());
    QVERIFY(login(first, uin, QStringLiteral("password000")) > 0);

    QSignalSpy replacedSpy(&first, &ClientLink::eventReceived);

    ClientLink second;
    second.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(second.isConnected());
    QVERIFY(login(second, uin, QStringLiteral("password000")) > 0);

    QTRY_VERIFY_WITH_TIMEOUT(!replacedSpy.isEmpty(), 5'000);
    bool replacedSeen = false;
    for (const QList<QVariant>& args : replacedSpy) {
        if (args.size() >= 2
            && args.at(0).toString() == QLatin1String("session.replaced")) {
            replacedSeen = true;
        }
    }
    QVERIFY(replacedSeen);
    // Вытесненное соединение закрывается сервером.
    QTRY_VERIFY_WITH_TIMEOUT(!first.isConnected(), 5'000);

    call(second, QStringLiteral("auth.logout"));
    second.disconnectFromServer();
}

void ClientLinkTest::requestFailsWhenDisconnected()
{
    ClientLink link;
    bool called = false;
    link.request(QStringLiteral("system.ping"), QJsonObject{},
                 [&](const RpcReply& reply) {
                     called = true;
                     QVERIFY(!reply.ok);
                     QCOMPARE(reply.errorCode,
                              QStringLiteral("NOT_CONNECTED"));
                 });
    QVERIFY(called);
}

QTEST_MAIN(ClientLinkTest)

#include "tst_client_link.moc"
