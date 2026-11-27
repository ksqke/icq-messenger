#include <QtTest>

#include <QCryptographicHash>
#include <QEventLoop>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>

#include "icq/client/client_link.h"
#include "icq/client/transfer_manager.h"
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
using icq::client::TransferManager;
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
    }
    return state->reply;
}

QJsonObject loginPayload(qint64 uin, const QString& password)
{
    return QJsonObject{{QStringLiteral("uin"), static_cast<double>(uin)},
                       {QStringLiteral("password"), password}};
}

} // namespace

class TransferManagerTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void uploadsAndDownloadsFile();

private:
    QJsonObject registerUser(ClientLink& link, const QString& nickname,
                             const QString& password);

    QTemporaryDir m_dir;
    Database* m_db = nullptr;
    std::unique_ptr<Server> m_server;
    quint16 m_port = 0;
    qint64 m_aliceUin = 0;
    qint64 m_bobUin = 0;
};

void TransferManagerTest::initTestCase()
{
    QVERIFY(m_dir.isValid());

    // Изолируем стандартные каталоги, чтобы файлы не уходили в ~/Downloads.
    qputenv("HOME", m_dir.filePath(QStringLiteral("home")).toUtf8());
    qputenv("XDG_CONFIG_HOME",
            m_dir.filePath(QStringLiteral("config")).toUtf8());
    QDir().mkpath(m_dir.filePath(QStringLiteral("home")));
    QDir().mkpath(m_dir.filePath(QStringLiteral("config")));

    QString error;
    ServerConfig config = ServerConfig::defaults();
    config.host = QStringLiteral("127.0.0.1");
    config.port = 0;
    config.databasePath = m_dir.filePath(QStringLiteral("tm.db"));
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

void TransferManagerTest::cleanupTestCase()
{
    if (m_server) {
        m_server->stop();
        m_server.reset();
    }
    delete m_db;
    m_db = nullptr;
}

QJsonObject TransferManagerTest::registerUser(ClientLink& link,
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

void TransferManagerTest::uploadsAndDownloadsFile()
{
    ClientLink aliceLink;
    ClientLink bobLink;

    QSignalSpy aliceConnected(&aliceLink, &ClientLink::connected);
    aliceLink.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_COMPARE_WITH_TIMEOUT(aliceConnected.count(), 1, 5'000);

    QSignalSpy bobConnected(&bobLink, &ClientLink::connected);
    bobLink.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_COMPARE_WITH_TIMEOUT(bobConnected.count(), 1, 5'000);

    m_aliceUin = static_cast<qint64>(
        registerUser(aliceLink, QStringLiteral("t-alice"),
                     QStringLiteral("password123"))
            .value(QStringLiteral("uin"))
            .toDouble());
    m_bobUin = static_cast<qint64>(
        registerUser(bobLink, QStringLiteral("t-bob"),
                     QStringLiteral("password456"))
            .value(QStringLiteral("uin"))
            .toDouble());
    QVERIFY(m_aliceUin > 0);
    QVERIFY(m_bobUin > 0);

    QVERIFY(call(aliceLink, QStringLiteral("auth.login"),
                 loginPayload(m_aliceUin, QStringLiteral("password123")))
                .ok);
    QVERIFY(call(bobLink, QStringLiteral("auth.login"),
                 loginPayload(m_bobUin, QStringLiteral("password456")))
                .ok);

    // Детерминированное содержимое на 300 КиБ: несколько чанков.
    QByteArray content;
    content.reserve(300 * 1024);
    for (int i = 0; i < 300 * 1024; ++i) {
        content.append(static_cast<char>('A' + (i % 26)));
    }
    const QString sha256 = QString::fromLatin1(
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());

    const QString sourcePath = m_dir.filePath(QStringLiteral("sample.bin"));
    {
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(content), static_cast<qint64>(content.size()));
    }

    TransferManager aliceTx(aliceLink);
    TransferManager bobTx(bobLink);

    QSignalSpy started(&aliceTx, &TransferManager::uploadStarted);
    QSignalSpy uploaded(&aliceTx, &TransferManager::uploadFinished);
    QSignalSpy aliceFailed(&aliceTx, &TransferManager::transferFailed);

    QVERIFY(aliceTx.sendFile(m_bobUin, sourcePath,
                             QStringLiteral("tm-file-1")));

    QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5'000);
    const qint64 transferId = started.first().at(0).toLongLong();
    QVERIFY(transferId > 0);
    QCOMPARE(started.first().at(3).toString(), QStringLiteral("sample.bin"));

    QTRY_COMPARE_WITH_TIMEOUT(uploaded.count(), 1, 10'000);
    QVERIFY2(aliceFailed.isEmpty(), "upload reported a failure");
    QVERIFY(uploaded.first().at(1).toLongLong() > 0);

    QSignalSpy downloaded(&bobTx, &TransferManager::downloadFinished);
    QSignalSpy bobFailed(&bobTx, &TransferManager::transferFailed);

    bobTx.download(transferId, QStringLiteral("sample.bin"), content.size(),
                   sha256);

    QTRY_VERIFY_WITH_TIMEOUT(downloaded.count() > 0 || !bobFailed.isEmpty(),
                             10'000);
    if (!bobFailed.isEmpty()) {
        qWarning() << "download failed:"
                   << bobFailed.first().at(1).toString();
    }
    QCOMPARE(downloaded.count(), 1);

    const QString savedPath = downloaded.first().at(1).toString();
    QVERIFY(QFile::exists(savedPath));

    QFile saved(savedPath);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    const QByteArray actual = saved.readAll();
    saved.close();
    QCOMPARE(actual.size(), content.size());
    QVERIFY(actual == content);
    QFile::remove(savedPath);

    call(aliceLink, QStringLiteral("auth.logout"));
    call(bobLink, QStringLiteral("auth.logout"));
    aliceLink.disconnectFromServer();
    bobLink.disconnectFromServer();
}

QTEST_MAIN(TransferManagerTest)

#include "tst_transfer_manager.moc"
