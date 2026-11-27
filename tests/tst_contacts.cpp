#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

#include "icq/server/auth_service.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/presence_service.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

using icq::ErrorCode;
using icq::server::AuthService;
using icq::server::ContactService;
using icq::server::Database;
using icq::server::PresenceService;
using icq::server::SessionManager;
using icq::server::UserRepository;

class ContactServiceTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void addAndList();
    void rejectsInvalidAdd();
    void renameAndRemove();
    void blockHidesPresence();

private:
    void registerUser(const QString& nickname, const QString& password,
                      qint64* uin, qint64* id);

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Database> m_db;
    std::unique_ptr<SessionManager> m_sessions;
    std::unique_ptr<UserRepository> m_users;
    std::unique_ptr<ContactService> m_contacts;
    std::unique_ptr<PresenceService> m_presence;
    std::unique_ptr<AuthService> m_auth;

    qint64 m_aliceUin = 0;
    qint64 m_bobUin = 0;
    qint64 m_aliceId = 0;
    qint64 m_bobId = 0;
};

void ContactServiceTest::init()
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
    m_auth = std::make_unique<AuthService>(
        *m_db, *m_sessions, *m_contacts, *m_presence, 1000);

    registerUser(QStringLiteral("alice"), QStringLiteral("password123"),
                 &m_aliceUin, &m_aliceId);
    registerUser(QStringLiteral("bob"), QStringLiteral("password456"),
                 &m_bobUin, &m_bobId);

    QVERIFY(m_auth->login(m_aliceUin, QStringLiteral("password123"), nullptr).ok);
    QVERIFY(m_auth->login(m_bobUin, QStringLiteral("password456"), nullptr).ok);
}

void ContactServiceTest::cleanup()
{
    m_auth.reset();
    m_presence.reset();
    m_contacts.reset();
    m_users.reset();
    m_sessions.reset();
    m_db.reset();
    m_dir.reset();
}

void ContactServiceTest::registerUser(const QString& nickname,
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

void ContactServiceTest::addAndList()
{
    const auto added = m_contacts->add(m_aliceId, m_bobUin,
                                       QStringLiteral("Bobby"));
    QVERIFY(added.ok);

    const QJsonObject contact =
        added.payload.value(QStringLiteral("contact")).toObject();
    QCOMPARE(static_cast<qint64>(
                 contact.value(QStringLiteral("uin")).toDouble()),
             m_bobUin);
    QCOMPARE(contact.value(QStringLiteral("nickname")).toString(),
             QStringLiteral("bob"));
    QCOMPARE(contact.value(QStringLiteral("alias")).toString(),
             QStringLiteral("Bobby"));
    QCOMPARE(contact.value(QStringLiteral("status")).toString(),
             QStringLiteral("online"));
    QCOMPARE(contact.value(QStringLiteral("is_blocked")).toBool(), false);

    const QJsonArray list = m_contacts->list(m_aliceId);
    QCOMPARE(list.size(), 1);
    QCOMPARE(m_contacts->ownersOf(m_bobId), QList<qint64>{m_aliceId});
    QVERIFY(m_contacts->isContact(m_aliceId, m_bobId));
    QVERIFY(!m_contacts->isContact(m_bobId, m_aliceId));
}

void ContactServiceTest::rejectsInvalidAdd()
{
    const auto self = m_contacts->add(m_aliceId, m_aliceUin, {});
    QVERIFY(!self.ok);
    QCOMPARE(static_cast<int>(self.code),
             static_cast<int>(ErrorCode::CannotAddSelf));

    const auto unknown = m_contacts->add(m_aliceId, 123'456'789, {});
    QVERIFY(!unknown.ok);
    QCOMPARE(static_cast<int>(unknown.code),
             static_cast<int>(ErrorCode::UserNotFound));

    const auto longAlias = m_contacts->add(
        m_aliceId, m_bobUin, QString(65, QLatin1Char('x')));
    QVERIFY(!longAlias.ok);
    QCOMPARE(static_cast<int>(longAlias.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    QVERIFY(m_contacts->add(m_aliceId, m_bobUin, {}).ok);
    const auto duplicate = m_contacts->add(m_aliceId, m_bobUin, {});
    QVERIFY(!duplicate.ok);
    QCOMPARE(static_cast<int>(duplicate.code),
             static_cast<int>(ErrorCode::ContactExists));
}

void ContactServiceTest::renameAndRemove()
{
    QVERIFY(m_contacts->add(m_aliceId, m_bobUin, {}).ok);

    QVERIFY(m_contacts->rename(m_aliceId, m_bobUin,
                               QStringLiteral("Bobby")).ok);
    QJsonObject contact = m_contacts->list(m_aliceId).first().toObject();
    QCOMPARE(contact.value(QStringLiteral("alias")).toString(),
             QStringLiteral("Bobby"));

    QVERIFY(m_contacts->rename(m_aliceId, m_bobUin, {}).ok);
    contact = m_contacts->list(m_aliceId).first().toObject();
    QVERIFY(contact.value(QStringLiteral("alias")).isNull());

    QVERIFY(m_contacts->remove(m_aliceId, m_bobUin).ok);
    QVERIFY(m_contacts->list(m_aliceId).isEmpty());

    const auto again = m_contacts->remove(m_aliceId, m_bobUin);
    QVERIFY(!again.ok);
    QCOMPARE(static_cast<int>(again.code),
             static_cast<int>(ErrorCode::ContactNotFound));
}

void ContactServiceTest::blockHidesPresence()
{
    QVERIFY(m_contacts->add(m_aliceId, m_bobUin, {}).ok);
    QCOMPARE(m_contacts->visibleStatus(m_aliceId, m_bobId),
             QStringLiteral("online"));

    QVERIFY(m_contacts->block(m_aliceId, m_bobUin).ok);
    QVERIFY(m_contacts->isBlocked(m_aliceId, m_bobId));
    QVERIFY(m_contacts->isBlocked(m_bobId, m_aliceId));
    QCOMPARE(m_contacts->visibleStatus(m_aliceId, m_bobId),
             QStringLiteral("offline"));

    const QJsonObject contact =
        m_contacts->list(m_aliceId).first().toObject();
    QCOMPARE(contact.value(QStringLiteral("status")).toString(),
             QStringLiteral("offline"));
    QCOMPARE(contact.value(QStringLiteral("is_blocked")).toBool(), true);
    QVERIFY(contact.value(QStringLiteral("last_seen")).isNull());

    QVERIFY(m_contacts->unblock(m_aliceId, m_bobUin).ok);
    QCOMPARE(m_contacts->visibleStatus(m_aliceId, m_bobId),
             QStringLiteral("online"));
}

QTEST_MAIN(ContactServiceTest)

#include "tst_contacts.moc"
