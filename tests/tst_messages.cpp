#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/message_service.h"
#include "icq/server/presence_service.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

using icq::ErrorCode;
using icq::server::AuthService;
using icq::server::ContactService;
using icq::server::Database;
using icq::server::MessageService;
using icq::server::PresenceService;
using icq::server::SessionManager;
using icq::server::UserRepository;

class MessageServiceTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void sendStoresAndDeduplicates();
    void rejectsInvalidMessages();
    void deliveredAndRead();
    void offlinePaging();

private:
    void registerUser(const QString& nickname, const QString& password,
                      qint64* uin, qint64* id);
    qint64 sendText(qint64 fromUin, qint64 toUin, const QString& clientMsgId,
                    const QString& body);

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Database> m_db;
    std::unique_ptr<SessionManager> m_sessions;
    std::unique_ptr<UserRepository> m_users;
    std::unique_ptr<ContactService> m_contacts;
    std::unique_ptr<PresenceService> m_presence;
    std::unique_ptr<MessageService> m_messages;
    std::unique_ptr<AuthService> m_auth;

    qint64 m_aliceUin = 0;
    qint64 m_bobUin = 0;
    qint64 m_aliceId = 0;
    qint64 m_bobId = 0;
};

void MessageServiceTest::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());

    m_db = std::make_unique<Database>();
    QString error;
    QVERIFY2(m_db->open(m_dir->filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(m_db->migrate(&error), qPrintable(error));

    m_sessions = std::make_unique<SessionManager>();
    m_users = std::make_unique<UserRepository>(*m_db);
    m_contacts = std::make_unique<ContactService>(*m_db, *m_sessions, *m_users);
    m_presence = std::make_unique<PresenceService>(
        *m_sessions, *m_db, *m_contacts, *m_users);
    m_messages = std::make_unique<MessageService>(
        *m_db, *m_sessions, *m_users, *m_contacts);
    m_auth = std::make_unique<AuthService>(
        *m_db, *m_sessions, *m_contacts, *m_presence, 1000);

    registerUser(QStringLiteral("alice"), QStringLiteral("password123"),
                 &m_aliceUin, &m_aliceId);
    registerUser(QStringLiteral("bob"), QStringLiteral("password456"),
                 &m_bobUin, &m_bobId);

    QVERIFY(m_auth->login(m_aliceUin, QStringLiteral("password123"), nullptr).ok);
    QVERIFY(m_auth->login(m_bobUin, QStringLiteral("password456"), nullptr).ok);
}

void MessageServiceTest::cleanup()
{
    m_auth.reset();
    m_messages.reset();
    m_presence.reset();
    m_contacts.reset();
    m_users.reset();
    m_sessions.reset();
    m_db.reset();
    m_dir.reset();
}

void MessageServiceTest::registerUser(const QString& nickname,
                                      const QString& password, qint64* uin,
                                      qint64* id)
{
    const auto registration = m_auth->registerUser(nickname, password);
    QVERIFY(registration.ok);
    *uin = static_cast<qint64>(
        registration.payload.value(QStringLiteral("uin")).toDouble());

    const auto user = m_users->byUin(*uin);
    QVERIFY(user.has_value());
    *id = user->id;
}

qint64 MessageServiceTest::sendText(qint64 fromUin, qint64 toUin,
                                    const QString& clientMsgId,
                                    const QString& body)
{
    const auto user = m_users->byUin(fromUin);
    if (!user) {
        return 0;
    }

    const auto result =
        m_messages->send(user->id, toUin, clientMsgId, body);
    if (!result.ok) {
        return 0;
    }
    return static_cast<qint64>(
        result.payload.value(QStringLiteral("server_id")).toDouble());
}

void MessageServiceTest::sendStoresAndDeduplicates()
{
    const qint64 firstId = sendText(m_aliceUin, m_bobUin,
                                    QStringLiteral("uuid-1"),
                                    QStringLiteral("hello bob"));

    const auto offline = m_messages->offline(m_bobId, std::nullopt, 0);
    QVERIFY(offline.ok);
    const QJsonArray messages =
        offline.payload.value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 1);

    const QJsonObject message = messages.first().toObject();
    QCOMPARE(static_cast<qint64>(
                 message.value(QStringLiteral("server_id")).toDouble()),
             firstId);
    QCOMPARE(static_cast<qint64>(
                 message.value(QStringLiteral("from_uin")).toDouble()),
             m_aliceUin);
    QCOMPARE(static_cast<qint64>(
                 message.value(QStringLiteral("to_uin")).toDouble()),
             m_bobUin);
    QCOMPARE(message.value(QStringLiteral("body")).toString(),
             QStringLiteral("hello bob"));
    QCOMPARE(message.value(QStringLiteral("msg_type")).toString(),
             QStringLiteral("text"));
    QVERIFY(message.value(QStringLiteral("delivered_at")).isNull());
    QVERIFY(message.value(QStringLiteral("file")).isNull());

    const auto history = m_messages->history(
        m_aliceId, m_bobUin, std::nullopt, 0);
    QVERIFY(history.ok);
    QCOMPARE(history.payload.value(QStringLiteral("messages"))
                 .toArray()
                 .size(),
             1);

    const qint64 duplicateId = sendText(m_aliceUin, m_bobUin,
                                        QStringLiteral("uuid-1"),
                                        QStringLiteral("hello bob"));
    QCOMPARE(duplicateId, firstId);
    QCOMPARE(m_messages->offline(m_bobId, std::nullopt, 0)
                 .payload.value(QStringLiteral("messages"))
                 .toArray()
                 .size(),
             1);

    sendText(m_aliceUin, m_bobUin, QStringLiteral("uuid-2"),
             QStringLiteral("second"));
    QCOMPARE(m_messages->offline(m_bobId, std::nullopt, 0)
                 .payload.value(QStringLiteral("messages"))
                 .toArray()
                 .size(),
             2);
}

void MessageServiceTest::rejectsInvalidMessages()
{
    const auto empty = m_messages->send(m_aliceId, m_bobUin,
                                        QStringLiteral("uuid-empty"), {});
    QVERIFY(!empty.ok);
    QCOMPARE(static_cast<int>(empty.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto noId = m_messages->send(m_aliceId, m_bobUin, {},
                                       QStringLiteral("body"));
    QVERIFY(!noId.ok);
    QCOMPARE(static_cast<int>(noId.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const QString largeBody(icq::limits::kMaxBodyBytes + 1, QLatin1Char('x'));
    const auto large = m_messages->send(m_aliceId, m_bobUin,
                                        QStringLiteral("uuid-large"),
                                        largeBody);
    QVERIFY(!large.ok);
    QCOMPARE(static_cast<int>(large.code),
             static_cast<int>(ErrorCode::MessageTooLarge));

    const auto self = m_messages->send(m_aliceId, m_aliceUin,
                                       QStringLiteral("uuid-self"),
                                       QStringLiteral("hi"));
    QVERIFY(!self.ok);
    QCOMPARE(static_cast<int>(self.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto unknown = m_messages->send(m_aliceId, 123'456'789,
                                          QStringLiteral("uuid-unknown"),
                                          QStringLiteral("hi"));
    QVERIFY(!unknown.ok);
    QCOMPARE(static_cast<int>(unknown.code),
             static_cast<int>(ErrorCode::UserNotFound));

    QVERIFY(m_contacts->block(m_aliceId, m_bobUin).ok);
    const auto blocked = m_messages->send(m_aliceId, m_bobUin,
                                          QStringLiteral("uuid-blocked"),
                                          QStringLiteral("hi"));
    QVERIFY(!blocked.ok);
    QCOMPARE(static_cast<int>(blocked.code),
             static_cast<int>(ErrorCode::Blocked));
}

void MessageServiceTest::deliveredAndRead()
{
    const qint64 serverId =
        sendText(m_aliceUin, m_bobUin, QStringLiteral("uuid-1"),
                 QStringLiteral("hello"));

    const auto delivered =
        m_messages->delivered(m_bobId, QList<qint64>{serverId});
    QVERIFY(delivered.ok);

    QCOMPARE(m_messages->offline(m_bobId, std::nullopt, 0)
                 .payload.value(QStringLiteral("messages"))
                 .toArray()
                 .size(),
             0);

    auto history = m_messages->history(m_aliceId, m_bobUin, std::nullopt, 0);
    QVERIFY(history.ok);
    QJsonObject message =
        history.payload.value(QStringLiteral("messages"))
            .toArray()
            .first()
            .toObject();
    QVERIFY(!message.value(QStringLiteral("delivered_at")).isNull());
    QVERIFY(message.value(QStringLiteral("read_at")).isNull());

    const auto read = m_messages->read(m_bobId, m_aliceUin, serverId);
    QVERIFY(read.ok);
    QCOMPARE(read.payload.value(QStringLiteral("updated")).toInt(), 1);

    history = m_messages->history(m_aliceId, m_bobUin, std::nullopt, 0);
    message = history.payload.value(QStringLiteral("messages"))
                  .toArray()
                  .first()
                  .toObject();
    QVERIFY(!message.value(QStringLiteral("read_at")).isNull());

    // Повторный read уже ничего не обновляет.
    const auto again = m_messages->read(m_bobId, m_aliceUin, serverId);
    QVERIFY(again.ok);
    QCOMPARE(again.payload.value(QStringLiteral("updated")).toInt(), 0);
}

void MessageServiceTest::offlinePaging()
{
    const qint64 first = sendText(m_aliceUin, m_bobUin,
                                  QStringLiteral("uuid-1"),
                                  QStringLiteral("one"));
    const qint64 second = sendText(m_aliceUin, m_bobUin,
                                   QStringLiteral("uuid-2"),
                                   QStringLiteral("two"));
    sendText(m_aliceUin, m_bobUin, QStringLiteral("uuid-3"),
             QStringLiteral("three"));
    QVERIFY(first > 0);
    QVERIFY(second > first);

    const auto page = m_messages->offline(m_bobId, std::nullopt, 2);
    QVERIFY(page.ok);
    QCOMPARE(page.payload.value(QStringLiteral("messages")).toArray().size(),
             2);
    QCOMPARE(page.payload.value(QStringLiteral("has_more")).toBool(), true);

    const auto next = m_messages->offline(m_bobId, second, 2);
    QVERIFY(next.ok);
    QCOMPARE(next.payload.value(QStringLiteral("messages")).toArray().size(),
             1);
    QCOMPARE(next.payload.value(QStringLiteral("has_more")).toBool(), false);
}

QTEST_MAIN(MessageServiceTest)

#include "tst_messages.moc"
