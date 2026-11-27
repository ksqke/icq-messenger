#include <QtTest>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlQuery>
#include <QTemporaryDir>

#include <memory>

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/contact_service.h"
#include "icq/server/database.h"
#include "icq/server/file_service.h"
#include "icq/server/message_service.h"
#include "icq/server/presence_service.h"
#include "icq/server/session_manager.h"
#include "icq/server/user_repository.h"

using icq::ErrorCode;
using icq::server::AuthService;
using icq::server::ContactService;
using icq::server::Database;
using icq::server::FileService;
using icq::server::MessageService;
using icq::server::PresenceService;
using icq::server::SessionManager;
using icq::server::UserRepository;

class FileServiceTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void fullTransferFlow();
    void uploadChecksumMismatch();
    void rejectsInvalidOffer();
    void rejectAndCancel();
    void cleanupExpiresTransfers();

private:
    void registerUser(const QString& nickname, const QString& password,
                      qint64* uin, qint64* id);
    qint64 offer(const QByteArray& content, const QString& clientMsgId,
                 const QString& filename = QStringLiteral("report.bin"),
                 const QString& mime = QStringLiteral("application/octet-stream"));
    void upload(qint64 transferId, const QByteArray& content);
    qint64 store(const QByteArray& content, const QString& clientMsgId,
                 const QString& filename = QStringLiteral("report.bin"));

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Database> m_db;
    std::unique_ptr<SessionManager> m_sessions;
    std::unique_ptr<UserRepository> m_users;
    std::unique_ptr<ContactService> m_contacts;
    std::unique_ptr<PresenceService> m_presence;
    std::unique_ptr<MessageService> m_messages;
    std::unique_ptr<FileService> m_files;
    std::unique_ptr<AuthService> m_auth;

    qint64 m_aliceUin = 0;
    qint64 m_bobUin = 0;
    qint64 m_aliceId = 0;
    qint64 m_bobId = 0;
    QString m_filesRoot;
};

void FileServiceTest::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());

    m_db = std::make_unique<Database>();
    QString error;
    QVERIFY2(m_db->open(m_dir->filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(m_db->migrate(&error), qPrintable(error));

    m_filesRoot = m_dir->filePath(QStringLiteral("files"));

    m_sessions = std::make_unique<SessionManager>();
    m_users = std::make_unique<UserRepository>(*m_db);
    m_contacts = std::make_unique<ContactService>(*m_db, *m_sessions, *m_users);
    m_presence = std::make_unique<PresenceService>(
        *m_sessions, *m_db, *m_contacts, *m_users);
    m_messages = std::make_unique<MessageService>(
        *m_db, *m_sessions, *m_users, *m_contacts);
    m_files = std::make_unique<FileService>(
        *m_db, *m_sessions, *m_users, *m_contacts, *m_messages, m_filesRoot);
    QVERIFY2(m_files->initialize(&error), qPrintable(error));
    m_auth = std::make_unique<AuthService>(
        *m_db, *m_sessions, *m_contacts, *m_presence, 1000);

    registerUser(QStringLiteral("alice"), QStringLiteral("password123"),
                 &m_aliceUin, &m_aliceId);
    registerUser(QStringLiteral("bob"), QStringLiteral("password456"),
                 &m_bobUin, &m_bobId);

    QVERIFY(m_auth->login(m_aliceUin, QStringLiteral("password123"), nullptr).ok);
    QVERIFY(m_auth->login(m_bobUin, QStringLiteral("password456"), nullptr).ok);
}

void FileServiceTest::cleanup()
{
    m_auth.reset();
    m_files.reset();
    m_messages.reset();
    m_presence.reset();
    m_contacts.reset();
    m_users.reset();
    m_sessions.reset();
    m_db.reset();
    m_dir.reset();
}

void FileServiceTest::registerUser(const QString& nickname,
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

qint64 FileServiceTest::offer(const QByteArray& content,
                              const QString& clientMsgId,
                              const QString& filename, const QString& mime)
{
    const QString sha256 = QString::fromLatin1(
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());

    const auto result = m_files->offer(
        m_aliceId, m_bobUin, clientMsgId, filename, content.size(), mime,
        sha256);
    if (!result.ok) {
        return 0;
    }
    return static_cast<qint64>(
        result.payload.value(QStringLiteral("transfer_id")).toDouble());
}

void FileServiceTest::upload(qint64 transferId, const QByteArray& content)
{
    qint64 offset = 0;
    while (offset < content.size()) {
        const QByteArray chunk =
            content.mid(offset, icq::limits::kFileChunkSize);
        const auto result = m_files->uploadChunk(m_aliceId, transferId,
                                                 offset, chunk);
        QVERIFY2(result.ok, qPrintable(result.message));
        offset += chunk.size();
    }

    const QString sha256 = QString::fromLatin1(
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    const auto complete =
        m_files->uploadComplete(m_aliceId, transferId, sha256);
    QVERIFY2(complete.ok, qPrintable(complete.message));
}

qint64 FileServiceTest::store(const QByteArray& content,
                              const QString& clientMsgId,
                              const QString& filename)
{
    const qint64 transferId = offer(content, clientMsgId, filename);
    if (transferId <= 0) {
        return 0;
    }
    upload(transferId, content);
    return transferId;
}

void FileServiceTest::fullTransferFlow()
{
    const QByteArray content =
        QByteArray("hello file transfer\n").repeated(5000);
    const QString sha256 = QString::fromLatin1(
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());

    const auto offerResult = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-1"),
        QStringLiteral("report.bin"), content.size(),
        QStringLiteral("application/octet-stream"), sha256);
    QVERIFY2(offerResult.ok, qPrintable(offerResult.message));
    QCOMPARE(offerResult.payload.value(QStringLiteral("chunk_size")).toInt(),
             icq::limits::kFileChunkSize);

    const qint64 transferId = static_cast<qint64>(
        offerResult.payload.value(QStringLiteral("transfer_id")).toDouble());
    QVERIFY(transferId > 0);

    // Повтор offer идемпотентен.
    const auto repeated = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-1"),
        QStringLiteral("report.bin"), content.size(),
        QStringLiteral("application/octet-stream"), sha256);
    QVERIFY(repeated.ok);
    QCOMPARE(static_cast<qint64>(
                 repeated.payload.value(QStringLiteral("transfer_id"))
                     .toDouble()),
             transferId);

    upload(transferId, content);

    const auto status = m_files->status(m_aliceId, transferId);
    QVERIFY(status.ok);
    const QJsonObject transfer =
        status.payload.value(QStringLiteral("transfer")).toObject();
    QCOMPARE(transfer.value(QStringLiteral("status")).toString(),
             QStringLiteral("stored"));
    QCOMPARE(static_cast<qint64>(
                 transfer.value(QStringLiteral("bytes_transferred"))
                     .toDouble()),
             static_cast<qint64>(content.size()));
    QVERIFY(!transfer.value(QStringLiteral("expires_at")).isNull());

    // Сообщение лежит в offline-очереди получателя.
    const auto offline = m_messages->offline(m_bobId, std::nullopt, 0);
    QVERIFY(offline.ok);
    const QJsonArray messages =
        offline.payload.value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 1);
    const QJsonObject message = messages.first().toObject();
    QCOMPARE(message.value(QStringLiteral("msg_type")).toString(),
             QStringLiteral("file"));
    QCOMPARE(static_cast<qint64>(
                 message.value(QStringLiteral("file"))
                     .toObject()
                     .value(QStringLiteral("transfer_id"))
                     .toDouble()),
             transferId);
    QCOMPARE(message.value(QStringLiteral("file"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("stored"));

    // Скачивание.
    const auto accept = m_files->accept(m_bobId, transferId);
    QVERIFY2(accept.ok, qPrintable(accept.message));
    QCOMPARE(accept.payload.value(QStringLiteral("status")).toString(),
             QStringLiteral("accepted"));

    QByteArray downloaded;
    qint64 offset = 0;
    for (;;) {
        const auto chunk = m_files->downloadChunk(
            m_bobId, transferId, offset, icq::limits::kFileChunkSize);
        QVERIFY2(chunk.ok, qPrintable(chunk.message));
        downloaded.append(QByteArray::fromBase64(
            chunk.payload.value(QStringLiteral("data"))
                .toString()
                .toLatin1()));
        offset = downloaded.size();
        if (chunk.payload.value(QStringLiteral("eof")).toBool()) {
            break;
        }
        QVERIFY(offset < content.size());
    }
    QCOMPARE(downloaded, content);

    const auto complete = m_files->downloadComplete(m_bobId, transferId,
                                                    sha256);
    QVERIFY2(complete.ok, qPrintable(complete.message));
    QCOMPARE(complete.payload.value(QStringLiteral("status")).toString(),
             QStringLiteral("completed"));

    const QString storedPath =
        QDir(m_filesRoot).filePath(QStringLiteral("store/%1").arg(transferId));
    QVERIFY(!QFileInfo::exists(storedPath));

    // Повторное завершение идемпотентно.
    QVERIFY(m_files->downloadComplete(m_bobId, transferId, sha256).ok);

    const auto finalStatus = m_files->status(m_aliceId, transferId);
    QVERIFY(finalStatus.ok);
    QCOMPARE(finalStatus.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("completed"));

    // Отправитель не может скачивать чужую передачу.
    const auto forbidden = m_files->downloadChunk(m_aliceId, transferId, 0, 10);
    QVERIFY(!forbidden.ok);
    QCOMPARE(static_cast<int>(forbidden.code),
             static_cast<int>(ErrorCode::Forbidden));
}

void FileServiceTest::uploadChecksumMismatch()
{
    const QByteArray content = QByteArray("real content");
    const qint64 transferId = offer(content, QStringLiteral("file-bad"));
    QVERIFY(transferId > 0);

    // Загружаем другие байты того же размера, но сообщаем хеш от content.
    QByteArray wrong = content;
    wrong[0] = 'R';
    QVERIFY(m_files->uploadChunk(m_aliceId, transferId, 0, wrong).ok);

    const QString sha256 = QString::fromLatin1(
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    const auto complete =
        m_files->uploadComplete(m_aliceId, transferId, sha256);
    QVERIFY(!complete.ok);
    QCOMPARE(static_cast<int>(complete.code),
             static_cast<int>(ErrorCode::ChecksumMismatch));

    const auto status = m_files->status(m_aliceId, transferId);
    QVERIFY(status.ok);
    QCOMPARE(status.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("failed"));

    QVERIFY(!QFileInfo::exists(
        QDir(m_filesRoot).filePath(QStringLiteral("tmp/%1.part")
                                       .arg(transferId))));
    QVERIFY(m_messages->offline(m_bobId, std::nullopt, 0)
                .payload.value(QStringLiteral("messages"))
                .toArray()
                .isEmpty());
}

void FileServiceTest::rejectsInvalidOffer()
{
    const QString sha256(64, QLatin1Char('a'));

    const auto tooLarge = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-large"),
        QStringLiteral("big.bin"), icq::limits::kMaxFileSize + 1,
        QStringLiteral("application/octet-stream"), sha256);
    QVERIFY(!tooLarge.ok);
    QCOMPARE(static_cast<int>(tooLarge.code),
             static_cast<int>(ErrorCode::FileTooLarge));

    const auto badHash = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-hash"),
        QStringLiteral("a.bin"), 10, QString(), QStringLiteral("not-a-hash"));
    QVERIFY(!badHash.ok);
    QCOMPARE(static_cast<int>(badHash.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto self = m_files->offer(
        m_aliceId, m_aliceUin, QStringLiteral("file-self"),
        QStringLiteral("a.bin"), 10, QString(), sha256);
    QVERIFY(!self.ok);
    QCOMPARE(static_cast<int>(self.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    const auto unknown = m_files->offer(
        m_aliceId, 123'456'789, QStringLiteral("file-unknown"),
        QStringLiteral("a.bin"), 10, QString(), sha256);
    QVERIFY(!unknown.ok);
    QCOMPARE(static_cast<int>(unknown.code),
             static_cast<int>(ErrorCode::UserNotFound));

    const auto badName = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-name"),
        QStringLiteral("../escape.bin"), 10, QString(), sha256);
    QVERIFY(!badName.ok);
    QCOMPARE(static_cast<int>(badName.code),
             static_cast<int>(ErrorCode::ValidationFailed));

    QVERIFY(m_contacts->block(m_aliceId, m_bobUin).ok);
    const auto blocked = m_files->offer(
        m_aliceId, m_bobUin, QStringLiteral("file-blocked"),
        QStringLiteral("a.bin"), 10, QString(), sha256);
    QVERIFY(!blocked.ok);
    QCOMPARE(static_cast<int>(blocked.code),
             static_cast<int>(ErrorCode::Blocked));
}

void FileServiceTest::rejectAndCancel()
{
    const QByteArray content = QByteArray("payload");
    const qint64 rejectedId =
        store(content, QStringLiteral("file-reject"));
    QVERIFY(rejectedId > 0);
    QVERIFY(m_files->reject(m_bobId, rejectedId, QStringLiteral("nope")).ok);

    auto status = m_files->status(m_aliceId, rejectedId);
    QVERIFY(status.ok);
    QCOMPARE(status.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("rejected"));
    QVERIFY(!QFileInfo::exists(
        QDir(m_filesRoot).filePath(QStringLiteral("store/%1").arg(rejectedId))));

    const qint64 cancelledId =
        store(content, QStringLiteral("file-cancel"));
    QVERIFY(cancelledId > 0);
    QVERIFY(m_files->cancel(m_bobId, cancelledId, QStringLiteral("changed mind"))
                .ok);

    status = m_files->status(m_aliceId, cancelledId);
    QVERIFY(status.ok);
    QCOMPARE(status.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("cancelled"));

    // Завершённую передачу нельзя отменить.
    const qint64 completedId = store(content, QStringLiteral("file-done"));
    QVERIFY(m_files->accept(m_bobId, completedId).ok);
    QVERIFY(m_files->downloadComplete(
                m_bobId, completedId,
                QString::fromLatin1(
                    QCryptographicHash::hash(content,
                                             QCryptographicHash::Sha256)
                        .toHex()))
                .ok);
    const auto tooLate = m_files->cancel(m_aliceId, completedId, {});
    QVERIFY(!tooLate.ok);
    QCOMPARE(static_cast<int>(tooLate.code),
             static_cast<int>(ErrorCode::TransferState));
}

void FileServiceTest::cleanupExpiresTransfers()
{
    const QByteArray content = QByteArray("expiring");

    const qint64 storedId = store(content, QStringLiteral("file-expire"));
    QVERIFY(storedId > 0);

    const qint64 uploadingId = offer(content, QStringLiteral("file-stale"));
    QVERIFY(uploadingId > 0);

    QSqlQuery expire(m_db->connection());
    expire.prepare(QStringLiteral(
        "UPDATE file_transfers SET expires_at = ? WHERE id = ?"));
    expire.addBindValue(QDateTime::currentMSecsSinceEpoch() - 1000);
    expire.addBindValue(storedId);
    QVERIFY(expire.exec());

    QSqlQuery stale(m_db->connection());
    stale.prepare(QStringLiteral(
        "UPDATE file_transfers SET created_at = ? WHERE id = ?"));
    stale.addBindValue(QDateTime::currentMSecsSinceEpoch()
                       - icq::limits::kUploadTtlMs - 1000);
    stale.addBindValue(uploadingId);
    QVERIFY(stale.exec());

    QVERIFY(m_files->cleanup() >= 2);

    const auto expired = m_files->status(m_aliceId, storedId);
    QVERIFY(expired.ok);
    QCOMPARE(expired.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("expired"));
    QVERIFY(!QFileInfo::exists(
        QDir(m_filesRoot).filePath(QStringLiteral("store/%1").arg(storedId))));

    const auto failed = m_files->status(m_aliceId, uploadingId);
    QVERIFY(failed.ok);
    QCOMPARE(failed.payload.value(QStringLiteral("transfer"))
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("failed"));
}

QTEST_MAIN(FileServiceTest)

#include "tst_files.moc"
