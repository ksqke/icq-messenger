#include <QtTest>

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QTcpSocket>
#include <QTemporaryDir>

#include "icq/limits.h"
#include "icq/protocol.h"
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

using icq::FrameResult;
using icq::ProtocolCodec;
using icq::server::AuthService;
using icq::server::ContactService;
using icq::server::Database;
using icq::server::Dispatcher;
using icq::server::FileService;
using icq::server::MessageService;
using icq::server::Server;
using icq::server::ServerConfig;
using icq::server::PresenceService;
using icq::server::SessionManager;
using icq::server::UserRepository;

namespace {

QJsonObject loginPayload(qint64 uin, const QString& password)
{
    return QJsonObject{
        {QStringLiteral("uin"), static_cast<double>(uin)},
        {QStringLiteral("password"), password},
    };
}

} // namespace

class TestClient
{
public:
    ~TestClient()
    {
        m_socket.abort();
    }

    bool connectTo(quint16 port, QString* error)
    {
        m_socket.connectToHost(QStringLiteral("127.0.0.1"), port);

        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5'000) {
            if (m_socket.state() == QAbstractSocket::ConnectedState) {
                return true;
            }
            if (m_socket.state() == QAbstractSocket::UnconnectedState) {
                *error = m_socket.errorString();
                return false;
            }
            QTest::qWait(10);
        }

        *error = QStringLiteral("connection timeout");
        return false;
    }

    bool isConnected() const
    {
        return m_socket.state() == QAbstractSocket::ConnectedState;
    }

    bool waitForDisconnect(int timeoutMs = 3'000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            if (m_socket.state() == QAbstractSocket::UnconnectedState) {
                return true;
            }
            QTest::qWait(10);
        }
        return m_socket.state() == QAbstractSocket::UnconnectedState;
    }

    std::optional<QJsonObject> request(quint64 id, const QString& method,
                                       const QJsonObject& payload)
    {
        const auto encoded =
            ProtocolCodec::encode(icq::makeRequest(id, method, payload));
        if (!encoded) {
            return std::nullopt;
        }

        m_socket.write(*encoded);
        m_socket.flush();
        return waitForResponse(id);
    }

    std::optional<QJsonObject> waitForEvent(const QString& event,
                                            int timeoutMs = 5'000)
    {
        for (int i = 0; i < m_pending.size(); ++i) {
            const QJsonObject frame = m_pending.at(i);
            if (icq::isEvent(frame) && icq::envelopeEvent(frame) == event) {
                return m_pending.takeAt(i);
            }
        }

        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            const int remaining =
                static_cast<int>(timeoutMs - timer.elapsed());
            const auto frame = waitForFrame(remaining);
            if (!frame) {
                return std::nullopt;
            }
            if (icq::isEvent(*frame) && icq::envelopeEvent(*frame) == event) {
                return frame;
            }
            m_pending.append(*frame);
        }
        return std::nullopt;
    }

private:
    std::optional<QJsonObject> waitForResponse(quint64 id,
                                               int timeoutMs = 5'000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            const int remaining =
                static_cast<int>(timeoutMs - timer.elapsed());
            const auto frame = waitForFrame(remaining);
            if (!frame) {
                return std::nullopt;
            }
            if (icq::isResponse(*frame)
                && icq::envelopeId(*frame) == id) {
                return frame;
            }
            m_pending.append(*frame);
        }
        return std::nullopt;
    }

    std::optional<QJsonObject> waitForFrame(int timeoutMs)
    {
        QElapsedTimer timer;
        timer.start();

        for (;;) {
            const FrameResult result = m_codec.nextFrame();
            if (result.status == FrameResult::Status::FrameReady) {
                return result.frame;
            }
            if (result.status == FrameResult::Status::Error) {
                return std::nullopt;
            }

            if (m_socket.bytesAvailable() > 0) {
                m_codec.append(m_socket.readAll());
                continue;
            }

            if (m_socket.state() == QAbstractSocket::UnconnectedState) {
                return std::nullopt;
            }

            if (timer.elapsed() >= timeoutMs) {
                return std::nullopt;
            }
            QTest::qWait(10);
        }
    }

    QTcpSocket m_socket;
    ProtocolCodec m_codec;
    QList<QJsonObject> m_pending;
};

class ServerIntegrationTest : public QObject
{
    Q_OBJECT

private slots:
    void twoClientsLoginAndKick();
};

void ServerIntegrationTest::twoClientsLoginAndKick()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QString error;

    ServerConfig config = ServerConfig::defaults();
    config.host = QStringLiteral("127.0.0.1");
    config.port = 0;
    config.databasePath = dir.filePath(QStringLiteral("test.db"));
    config.filesRoot = dir.filePath(QStringLiteral("files"));
    config.maxConnections = 10;

    Database db;
    QVERIFY2(db.open(config.databasePath, &error), qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    SessionManager sessions;
    UserRepository users(db);
    ContactService contacts(db, sessions, users);
    PresenceService presence(sessions, db, contacts, users);
    MessageService messages(db, sessions, users, contacts);
    FileService files(db, sessions, users, contacts, messages,
                      config.filesRoot);
    QVERIFY2(files.initialize(&error), qPrintable(error));
    AuthService auth(db, sessions, contacts, presence, 1000);
    Dispatcher dispatcher(auth, users, contacts, presence, messages, files);
    Server server(config, db, sessions, auth, presence, files, dispatcher);

    QVERIFY2(server.start(&error), qPrintable(error));
    const quint16 port = server.port();
    QVERIFY(port != 0);

    TestClient alice;
    TestClient bob;
    QVERIFY2(alice.connectTo(port, &error), qPrintable(error));
    QVERIFY2(bob.connectTo(port, &error), qPrintable(error));

    const auto registerAlice = alice.request(
        1, QStringLiteral("auth.register"),
        QJsonObject{{QStringLiteral("nickname"), QStringLiteral("alice")},
                    {QStringLiteral("password"), QStringLiteral("password123")}});
    QVERIFY(registerAlice.has_value());
    QVERIFY(registerAlice->value(QStringLiteral("ok")).toBool());
    const qint64 aliceUin = static_cast<qint64>(
        registerAlice->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("uin"))
            .toDouble());
    QVERIFY(aliceUin >= 100'000);

    const auto registerBob = bob.request(
        2, QStringLiteral("auth.register"),
        QJsonObject{{QStringLiteral("nickname"), QStringLiteral("bob")},
                    {QStringLiteral("password"), QStringLiteral("password456")}});
    QVERIFY(registerBob.has_value());
    QVERIFY(registerBob->value(QStringLiteral("ok")).toBool());
    const qint64 bobUin = static_cast<qint64>(
        registerBob->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("uin"))
            .toDouble());
    QVERIFY(bobUin != aliceUin);

    const auto badLogin = bob.request(
        3, QStringLiteral("auth.login"),
        loginPayload(aliceUin, QStringLiteral("wrong-password")));
    QVERIFY(badLogin.has_value());
    QVERIFY(!badLogin->value(QStringLiteral("ok")).toBool());
    QCOMPARE(badLogin->value(QStringLiteral("error"))
                 .toObject()
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("AUTH_FAILED"));

    const auto loginAlice = alice.request(
        4, QStringLiteral("auth.login"),
        loginPayload(aliceUin, QStringLiteral("password123")));
    QVERIFY(loginAlice.has_value());
    QVERIFY(loginAlice->value(QStringLiteral("ok")).toBool());
    QCOMPARE(loginAlice->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("profile"))
                 .toObject()
                 .value(QStringLiteral("uin"))
                 .toDouble(),
             static_cast<double>(aliceUin));

    const auto loginBob = bob.request(
        5, QStringLiteral("auth.login"),
        loginPayload(bobUin, QStringLiteral("password456")));
    QVERIFY(loginBob.has_value());
    QVERIFY(loginBob->value(QStringLiteral("ok")).toBool());

    const auto addContact = alice.request(
        6, QStringLiteral("contacts.add"),
        QJsonObject{{QStringLiteral("uin"), static_cast<double>(bobUin)},
                    {QStringLiteral("alias"), QStringLiteral("Bobby")}});
    QVERIFY(addContact.has_value());
    QVERIFY(addContact->value(QStringLiteral("ok")).toBool());
    const QJsonObject contact = addContact->value(QStringLiteral("payload"))
                                    .toObject()
                                    .value(QStringLiteral("contact"))
                                    .toObject();
    QCOMPARE(static_cast<qint64>(
                 contact.value(QStringLiteral("uin")).toDouble()),
             bobUin);
    QCOMPARE(contact.value(QStringLiteral("alias")).toString(),
             QStringLiteral("Bobby"));
    QCOMPARE(contact.value(QStringLiteral("status")).toString(),
             QStringLiteral("online"));

    const auto away = bob.request(
        7, QStringLiteral("presence.set_status"),
        QJsonObject{{QStringLiteral("status"), QStringLiteral("away")}});
    QVERIFY(away.has_value());
    QVERIFY(away->value(QStringLiteral("ok")).toBool());

    const auto awayEvent = alice.waitForEvent(QStringLiteral("presence.update"));
    QVERIFY(awayEvent.has_value());
    QCOMPARE(static_cast<qint64>(awayEvent->value(QStringLiteral("payload"))
                                     .toObject()
                                     .value(QStringLiteral("uin"))
                                     .toDouble()),
             bobUin);
    QCOMPARE(awayEvent->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("away"));

    const auto block = alice.request(
        8, QStringLiteral("contacts.block"),
        QJsonObject{{QStringLiteral("uin"), static_cast<double>(bobUin)}});
    QVERIFY(block.has_value());
    QVERIFY(block->value(QStringLiteral("ok")).toBool());

    const auto dnd = bob.request(
        9, QStringLiteral("presence.set_status"),
        QJsonObject{{QStringLiteral("status"), QStringLiteral("dnd")}});
    QVERIFY(dnd.has_value());
    QVERIFY(dnd->value(QStringLiteral("ok")).toBool());
    QVERIFY(!alice.waitForEvent(QStringLiteral("presence.update"), 300)
                 .has_value());

    const auto unblock = alice.request(
        10, QStringLiteral("contacts.unblock"),
        QJsonObject{{QStringLiteral("uin"), static_cast<double>(bobUin)}});
    QVERIFY(unblock.has_value());
    QVERIFY(unblock->value(QStringLiteral("ok")).toBool());

    const auto online = bob.request(
        11, QStringLiteral("presence.set_status"),
        QJsonObject{{QStringLiteral("status"), QStringLiteral("online")}});
    QVERIFY(online.has_value());
    QVERIFY(online->value(QStringLiteral("ok")).toBool());

    const auto onlineEvent = alice.waitForEvent(QStringLiteral("presence.update"));
    QVERIFY(onlineEvent.has_value());
    QCOMPARE(onlineEvent->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("online"));

    const auto sendMessage = alice.request(
        12, QStringLiteral("messages.send"),
        QJsonObject{
            {QStringLiteral("to_uin"), static_cast<double>(bobUin)},
            {QStringLiteral("client_msg_id"), QStringLiteral("itest-1")},
            {QStringLiteral("body"), QStringLiteral("hi bob")}});
    QVERIFY(sendMessage.has_value());
    QVERIFY(sendMessage->value(QStringLiteral("ok")).toBool());
    const qint64 serverId = static_cast<qint64>(
        sendMessage->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("server_id"))
            .toDouble());
    QVERIFY(serverId > 0);

    const auto newEvent = bob.waitForEvent(QStringLiteral("message.new"));
    QVERIFY(newEvent.has_value());
    const QJsonObject newMessage = newEvent->value(QStringLiteral("payload"))
                                       .toObject()
                                       .value(QStringLiteral("message"))
                                       .toObject();
    QCOMPARE(static_cast<qint64>(
                 newMessage.value(QStringLiteral("server_id")).toDouble()),
             serverId);
    QCOMPARE(static_cast<qint64>(
                 newMessage.value(QStringLiteral("from_uin")).toDouble()),
             aliceUin);
    QCOMPARE(newMessage.value(QStringLiteral("body")).toString(),
             QStringLiteral("hi bob"));

    const auto delivered = bob.request(
        12, QStringLiteral("messages.delivered"),
        QJsonObject{{QStringLiteral("server_ids"),
                     QJsonArray{static_cast<double>(serverId)}}});
    QVERIFY(delivered.has_value());
    QVERIFY(delivered->value(QStringLiteral("ok")).toBool());

    const auto deliveredEvent =
        alice.waitForEvent(QStringLiteral("message.delivered"));
    QVERIFY(deliveredEvent.has_value());
    QCOMPARE(static_cast<qint64>(
                 deliveredEvent->value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("peer_uin"))
                     .toDouble()),
             bobUin);
    const QJsonArray deliveredItems =
        deliveredEvent->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("items"))
            .toArray();
    QCOMPARE(deliveredItems.size(), 1);
    QCOMPARE(static_cast<qint64>(
                 deliveredItems.first()
                     .toObject()
                     .value(QStringLiteral("server_id"))
                     .toDouble()),
             serverId);

    const auto read = bob.request(
        13, QStringLiteral("messages.read"),
        QJsonObject{
            {QStringLiteral("peer_uin"), static_cast<double>(aliceUin)},
            {QStringLiteral("up_to_server_id"),
             static_cast<double>(serverId)}});
    QVERIFY(read.has_value());
    QVERIFY(read->value(QStringLiteral("ok")).toBool());
    QCOMPARE(read->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("updated"))
                 .toInt(),
             1);

    const auto readEvent = alice.waitForEvent(QStringLiteral("message.read"));
    QVERIFY(readEvent.has_value());
    QCOMPARE(static_cast<qint64>(
                 readEvent->value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("up_to_server_id"))
                     .toDouble()),
             serverId);

    // --- Файловый обмен по сети ---
    const QByteArray fileContent = QByteArray("integration file payload\n")
                                       .repeated(4000);
    const QString fileSha = QString::fromLatin1(
        QCryptographicHash::hash(fileContent, QCryptographicHash::Sha256)
            .toHex());

    const auto fileOffer = alice.request(
        20, QStringLiteral("files.offer"),
        QJsonObject{
            {QStringLiteral("to_uin"), static_cast<double>(bobUin)},
            {QStringLiteral("client_msg_id"), QStringLiteral("itest-file-1")},
            {QStringLiteral("filename"), QStringLiteral("payload.bin")},
            {QStringLiteral("size"), static_cast<double>(fileContent.size())},
            {QStringLiteral("mime"), QStringLiteral("application/octet-stream")},
            {QStringLiteral("sha256"), fileSha}});
    QVERIFY(fileOffer.has_value());
    QVERIFY2(fileOffer->value(QStringLiteral("ok")).toBool(),
             qPrintable(QJsonDocument(*fileOffer).toJson()));
    const qint64 transferId = static_cast<qint64>(
        fileOffer->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("transfer_id"))
            .toDouble());
    QVERIFY(transferId > 0);
    const int chunkSize = fileOffer->value(QStringLiteral("payload"))
                              .toObject()
                              .value(QStringLiteral("chunk_size"))
                              .toInt();
    QCOMPARE(chunkSize, icq::limits::kFileChunkSize);

    for (int offset = 0; offset < fileContent.size(); offset += chunkSize) {
        const QByteArray chunk = fileContent.mid(offset, chunkSize);
        const auto uploaded = alice.request(
            21, QStringLiteral("files.upload_chunk"),
            QJsonObject{
                {QStringLiteral("transfer_id"),
                 static_cast<double>(transferId)},
                {QStringLiteral("offset"), static_cast<double>(offset)},
                {QStringLiteral("data"),
                 QString::fromLatin1(chunk.toBase64())}});
        QVERIFY(uploaded.has_value());
        QVERIFY(uploaded->value(QStringLiteral("ok")).toBool());
        QCOMPARE(static_cast<qint64>(
                     uploaded->value(QStringLiteral("payload"))
                         .toObject()
                         .value(QStringLiteral("received"))
                         .toDouble()),
                 static_cast<qint64>(offset + chunk.size()));
    }

    const auto uploadDone = alice.request(
        22, QStringLiteral("files.upload_complete"),
        QJsonObject{{QStringLiteral("transfer_id"),
                     static_cast<double>(transferId)},
                    {QStringLiteral("sha256"), fileSha}});
    QVERIFY(uploadDone.has_value());
    QVERIFY2(uploadDone->value(QStringLiteral("ok")).toBool(),
             qPrintable(QJsonDocument(*uploadDone).toJson()));
    QCOMPARE(uploadDone->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("stored"));
    const qint64 fileMessageId = static_cast<qint64>(
        uploadDone->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("server_id"))
            .toDouble());
    QVERIFY(fileMessageId > 0);

    const auto storedEvent = alice.waitForEvent(QStringLiteral("file.stored"));
    QVERIFY(storedEvent.has_value());

    const auto fileEvent = bob.waitForEvent(QStringLiteral("message.new"));
    QVERIFY(fileEvent.has_value());
    const QJsonObject fileMessage =
        fileEvent->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("message"))
            .toObject();
    QCOMPARE(fileMessage.value(QStringLiteral("msg_type")).toString(),
             QStringLiteral("file"));
    QCOMPARE(static_cast<qint64>(
                 fileMessage.value(QStringLiteral("file"))
                     .toObject()
                     .value(QStringLiteral("transfer_id"))
                     .toDouble()),
             transferId);
    QCOMPARE(fileMessage.value(QStringLiteral("file"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("stored"));

    const auto fileAccept = bob.request(
        20, QStringLiteral("files.accept"),
        QJsonObject{{QStringLiteral("transfer_id"),
                     static_cast<double>(transferId)}});
    QVERIFY(fileAccept.has_value());
    QVERIFY(fileAccept->value(QStringLiteral("ok")).toBool());
    QCOMPARE(fileAccept->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("filename"))
                 .toString(),
             QStringLiteral("payload.bin"));

    const auto acceptEvent = alice.waitForEvent(QStringLiteral("file.accepted"));
    QVERIFY(acceptEvent.has_value());

    QByteArray downloaded;
    for (;;) {
        const auto chunkResult = bob.request(
            21, QStringLiteral("files.download_chunk"),
            QJsonObject{
                {QStringLiteral("transfer_id"),
                 static_cast<double>(transferId)},
                {QStringLiteral("offset"),
                 static_cast<double>(downloaded.size())},
                {QStringLiteral("max_len"),
                 static_cast<double>(chunkSize)}});
        QVERIFY(chunkResult.has_value());
        QVERIFY(chunkResult->value(QStringLiteral("ok")).toBool());
        const QJsonObject chunkPayload =
            chunkResult->value(QStringLiteral("payload")).toObject();
        downloaded.append(QByteArray::fromBase64(
            chunkPayload.value(QStringLiteral("data"))
                .toString()
                .toLatin1()));
        if (chunkPayload.value(QStringLiteral("eof")).toBool()) {
            break;
        }
    }
    QCOMPARE(downloaded, fileContent);

    const auto downloadDone = bob.request(
        22, QStringLiteral("files.download_complete"),
        QJsonObject{{QStringLiteral("transfer_id"),
                     static_cast<double>(transferId)},
                    {QStringLiteral("sha256"), fileSha}});
    QVERIFY(downloadDone.has_value());
    QVERIFY(downloadDone->value(QStringLiteral("ok")).toBool());
    QCOMPARE(downloadDone->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("completed"));

    const auto completedEvent =
        alice.waitForEvent(QStringLiteral("file.completed"));
    QVERIFY(completedEvent.has_value());

    const auto fileStatus = alice.request(
        23, QStringLiteral("files.status"),
        QJsonObject{{QStringLiteral("transfer_id"),
                     static_cast<double>(transferId)}});
    QVERIFY(fileStatus.has_value());
    QVERIFY(fileStatus->value(QStringLiteral("ok")).toBool());
    QCOMPARE(fileStatus->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("completed"));

    // Отправитель не может скачивать собственный файл.
    const auto forbiddenDownload = alice.request(
        24, QStringLiteral("files.download_chunk"),
        QJsonObject{{QStringLiteral("transfer_id"),
                     static_cast<double>(transferId)},
                    {QStringLiteral("offset"), 0.0},
                    {QStringLiteral("max_len"), 16.0}});
    QVERIFY(forbiddenDownload.has_value());
    QVERIFY(!forbiddenDownload->value(QStringLiteral("ok")).toBool());
    QCOMPARE(forbiddenDownload->value(QStringLiteral("error"))
                 .toObject()
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("FORBIDDEN"));

    TestClient aliceSecond;
    QVERIFY2(aliceSecond.connectTo(port, &error), qPrintable(error));

    const auto loginSecond = aliceSecond.request(
        6, QStringLiteral("auth.login"),
        loginPayload(aliceUin, QStringLiteral("password123")));
    QVERIFY(loginSecond.has_value());
    QVERIFY(loginSecond->value(QStringLiteral("ok")).toBool());

    const auto replaced = alice.waitForEvent(QStringLiteral("session.replaced"));
    QVERIFY(replaced.has_value());
    QCOMPARE(replaced->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("reason"))
                 .toString(),
             QStringLiteral("new_login"));
    QVERIFY(alice.waitForDisconnect());
    QVERIFY(bob.isConnected());

    const auto logout = aliceSecond.request(
        7, QStringLiteral("auth.logout"), QJsonObject{});
    QVERIFY(logout.has_value());
    QVERIFY(logout->value(QStringLiteral("ok")).toBool());
    QVERIFY(aliceSecond.waitForDisconnect());

    // Alice офлайн: сообщение от Bob должно попасть в offline-очередь.
    const auto offlineSend = bob.request(
        14, QStringLiteral("messages.send"),
        QJsonObject{
            {QStringLiteral("to_uin"), static_cast<double>(aliceUin)},
            {QStringLiteral("client_msg_id"), QStringLiteral("itest-offline")},
            {QStringLiteral("body"), QStringLiteral("offline hi")}});
    QVERIFY(offlineSend.has_value());
    QVERIFY(offlineSend->value(QStringLiteral("ok")).toBool());
    const qint64 offlineId = static_cast<qint64>(
        offlineSend->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("server_id"))
            .toDouble());

    TestClient aliceThird;
    QVERIFY2(aliceThird.connectTo(port, &error), qPrintable(error));
    const auto loginThird = aliceThird.request(
        1, QStringLiteral("auth.login"),
        loginPayload(aliceUin, QStringLiteral("password123")));
    QVERIFY(loginThird.has_value());
    QVERIFY(loginThird->value(QStringLiteral("ok")).toBool());
    QCOMPARE(loginThird->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("offline_count"))
                 .toInt(),
             1);

    const auto offline = aliceThird.request(
        2, QStringLiteral("messages.offline"), QJsonObject{});
    QVERIFY(offline.has_value());
    QVERIFY(offline->value(QStringLiteral("ok")).toBool());
    const QJsonArray offlineMessages =
        offline->value(QStringLiteral("payload"))
            .toObject()
            .value(QStringLiteral("messages"))
            .toArray();
    QCOMPARE(offlineMessages.size(), 1);
    QCOMPARE(static_cast<qint64>(
                 offlineMessages.first()
                     .toObject()
                     .value(QStringLiteral("server_id"))
                     .toDouble()),
             offlineId);
    QCOMPARE(offlineMessages.first()
                 .toObject()
                 .value(QStringLiteral("body"))
                 .toString(),
             QStringLiteral("offline hi"));

    const auto offlineDelivered = aliceThird.request(
        3, QStringLiteral("messages.delivered"),
        QJsonObject{{QStringLiteral("server_ids"),
                     QJsonArray{static_cast<double>(offlineId)}}});
    QVERIFY(offlineDelivered.has_value());
    QVERIFY(offlineDelivered->value(QStringLiteral("ok")).toBool());

    const auto offlineReceipt =
        bob.waitForEvent(QStringLiteral("message.delivered"));
    QVERIFY(offlineReceipt.has_value());
    QCOMPARE(static_cast<qint64>(
                 offlineReceipt->value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("peer_uin"))
                     .toDouble()),
             aliceUin);

    const auto thirdLogout = aliceThird.request(
        4, QStringLiteral("auth.logout"), QJsonObject{});
    QVERIFY(thirdLogout.has_value());
    QVERIFY(thirdLogout->value(QStringLiteral("ok")).toBool());

    TestClient probe;
    QVERIFY2(probe.connectTo(port, &error), qPrintable(error));
    const auto pong = probe.request(
        8, QStringLiteral("system.ping"),
        QJsonObject{{QStringLiteral("ts"), 123}});
    QVERIFY(pong.has_value());
    QVERIFY(pong->value(QStringLiteral("ok")).toBool());
    QCOMPARE(pong->value(QStringLiteral("payload"))
                 .toObject()
                 .value(QStringLiteral("ts"))
                 .toInt(),
             123);

    server.stop();
}

QTEST_MAIN(ServerIntegrationTest)

#include "tst_server_integration.moc"
