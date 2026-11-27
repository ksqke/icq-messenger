#include <QtTest>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlQuery>
#include <QTemporaryDir>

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

namespace {

qint64 userIdByUin(Database& db, qint64 uin)
{
    QSqlQuery query(db.connection());
    query.prepare(QStringLiteral("SELECT id FROM users WHERE uin = ?"));
    query.addBindValue(uin);
    if (!query.exec() || !query.next()) {
        return 0;
    }
    return query.value(0).toLongLong();
}

} // namespace

class AuthServiceTest : public QObject
{
    Q_OBJECT

private slots:
    void registerAndLogin();
    void rejectsInvalidRegistration();
    void rejectsWrongPassword();
    void logoutRemovesSession();
    void uinIsUnique();
    void contactsSnapshot();
};

void AuthServiceTest::registerAndLogin()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto registration =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("password123"));
    QVERIFY(registration.ok);
    QCOMPARE(registration.payload.value(QStringLiteral("nickname")).toString(),
             QStringLiteral("alice"));

    const qint64 uin = static_cast<qint64>(
        registration.payload.value(QStringLiteral("uin")).toDouble());
    QVERIFY(uin >= 100'000);
    QVERIFY(uin <= 999'999'999);

    const auto failed =
        auth.login(uin, QStringLiteral("wrong-password"), nullptr);
    QVERIFY(!failed.ok);
    QCOMPARE(static_cast<int>(failed.code),
             static_cast<int>(ErrorCode::AuthFailed));
    QCOMPARE(sessions.count(), 0);

    const auto login =
        auth.login(uin, QStringLiteral("password123"), nullptr);
    QVERIFY(login.ok);
    QCOMPARE(login.uin, uin);
    QVERIFY(login.userId > 0);
    QVERIFY(sessions.isOnline(login.userId));

    const QJsonObject profile =
        login.payload.value(QStringLiteral("profile")).toObject();
    QCOMPARE(static_cast<qint64>(profile.value(QStringLiteral("uin")).toDouble()),
             uin);
    QCOMPARE(profile.value(QStringLiteral("nickname")).toString(),
             QStringLiteral("alice"));
    QVERIFY(login.payload.value(QStringLiteral("contacts")).isArray());
    QCOMPARE(login.payload.value(QStringLiteral("offline_count")).toInt(), 0);
}

void AuthServiceTest::rejectsInvalidRegistration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto emptyNickname =
        auth.registerUser(QString(), QStringLiteral("password123"));
    QVERIFY(!emptyNickname.ok);
    QCOMPARE(static_cast<int>(emptyNickname.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto longNickname =
        auth.registerUser(QString(65, QLatin1Char('n')),
                          QStringLiteral("password123"));
    QVERIFY(!longNickname.ok);
    QCOMPARE(static_cast<int>(longNickname.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto shortPassword =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("short"));
    QVERIFY(!shortPassword.ok);
    QCOMPARE(static_cast<int>(shortPassword.code),
             static_cast<int>(ErrorCode::ValidationFailed));
}

void AuthServiceTest::rejectsWrongPassword()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto registration =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("password123"));
    QVERIFY(registration.ok);
    const qint64 uin = static_cast<qint64>(
        registration.payload.value(QStringLiteral("uin")).toDouble());

    const auto login = auth.login(uin, QStringLiteral("wrong-password"), nullptr);
    QVERIFY(!login.ok);
    QCOMPARE(static_cast<int>(login.code),
             static_cast<int>(ErrorCode::AuthFailed));
    QCOMPARE(sessions.count(), 0);
}

void AuthServiceTest::logoutRemovesSession()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto registration =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("password123"));
    QVERIFY(registration.ok);
    const qint64 uin = static_cast<qint64>(
        registration.payload.value(QStringLiteral("uin")).toDouble());

    const auto login = auth.login(uin, QStringLiteral("password123"), nullptr);
    QVERIFY(login.ok);
    QVERIFY(sessions.isOnline(login.userId));

    auth.logout(login.userId, nullptr);
    QVERIFY(!sessions.isOnline(login.userId));
}

void AuthServiceTest::uinIsUnique()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto first =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("password123"));
    const auto second =
        auth.registerUser(QStringLiteral("bob"), QStringLiteral("password456"));
    QVERIFY(first.ok);
    QVERIFY(second.ok);

    const qint64 firstUin = static_cast<qint64>(
        first.payload.value(QStringLiteral("uin")).toDouble());
    const qint64 secondUin = static_cast<qint64>(
        second.payload.value(QStringLiteral("uin")).toDouble());
    QVERIFY(firstUin != secondUin);
}

void AuthServiceTest::contactsSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    AuthService auth(db, sessions, contacts, presence, 1000);

    const auto alice =
        auth.registerUser(QStringLiteral("alice"), QStringLiteral("password123"));
    const auto bob =
        auth.registerUser(QStringLiteral("bob"), QStringLiteral("password456"));
    QVERIFY(alice.ok);
    QVERIFY(bob.ok);

    const qint64 aliceUin = static_cast<qint64>(
        alice.payload.value(QStringLiteral("uin")).toDouble());
    const qint64 bobUin = static_cast<qint64>(
        bob.payload.value(QStringLiteral("uin")).toDouble());

    const qint64 aliceId = userIdByUin(db, aliceUin);
    const qint64 bobId = userIdByUin(db, bobUin);
    QVERIFY(aliceId > 0);
    QVERIFY(bobId > 0);

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QSqlQuery insert(db.connection());
    insert.prepare(QStringLiteral(
        "INSERT INTO contacts (owner_id, contact_id, alias, added_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?)"));
    insert.addBindValue(aliceId);
    insert.addBindValue(bobId);
    insert.addBindValue(QStringLiteral("Bobby"));
    insert.addBindValue(now);
    insert.addBindValue(now);
    QVERIFY(insert.exec());

    const auto login = auth.login(aliceUin, QStringLiteral("password123"), nullptr);
    QVERIFY(login.ok);

    const QJsonArray contactList =
        login.payload.value(QStringLiteral("contacts")).toArray();
    QCOMPARE(contactList.size(), 1);

    const QJsonObject contact = contactList.first().toObject();
    QCOMPARE(static_cast<qint64>(contact.value(QStringLiteral("uin")).toDouble()),
             bobUin);
    QCOMPARE(contact.value(QStringLiteral("nickname")).toString(),
             QStringLiteral("bob"));
    QCOMPARE(contact.value(QStringLiteral("alias")).toString(),
             QStringLiteral("Bobby"));
    QCOMPARE(contact.value(QStringLiteral("status")).toString(),
             QStringLiteral("offline"));
    QCOMPARE(contact.value(QStringLiteral("is_blocked")).toBool(), false);
}

QTEST_MAIN(AuthServiceTest)

#include "tst_auth_service.moc"
