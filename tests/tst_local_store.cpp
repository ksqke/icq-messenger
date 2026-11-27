#include <QtTest>

#include <QDir>
#include <QTemporaryDir>

#include "icq/client/local_store.h"

using icq::client::ChatMessage;
using icq::client::LocalStore;

namespace {

ChatMessage textMessage(qint64 serverId, const QString& clientId,
                        qint64 from, qint64 to, const QString& body,
                        qint64 sentAt)
{
    ChatMessage message;
    message.serverId = serverId;
    message.clientMsgId = clientId;
    message.fromUin = from;
    message.toUin = to;
    message.body = body;
    message.sentAt = sentAt;
    return message;
}

} // namespace

class LocalStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void savesAndLoadsInOrder();
    void upsertsServerIdAndFlags();
    void tracksFileStatus();
    void limitsDialog();
    void ignoresMessagesWithoutClientId();

private:
    QTemporaryDir m_dir;
    std::unique_ptr<LocalStore> m_store;
};

void LocalStoreTest::init()
{
    QVERIFY(m_dir.isValid());
    // Своя БД на каждый тест: данные не протекают между слотами.
    m_store = std::make_unique<LocalStore>(
        m_dir.filePath(QStringLiteral("%1.db")
                           .arg(QString::fromLatin1(
                               QTest::currentTestFunction()))));
    QString error;
    QVERIFY2(m_store->open(&error), qPrintable(error));
}

void LocalStoreTest::cleanup()
{
    m_store.reset();
}

void LocalStoreTest::savesAndLoadsInOrder()
{
    m_store->saveMessage(200, textMessage(1, QStringLiteral("a"), 100, 200,
                                          QStringLiteral("first"), 1000));
    m_store->saveMessage(200, textMessage(2, QStringLiteral("b"), 200, 100,
                                          QStringLiteral("second"), 2000));
    m_store->saveMessage(200, textMessage(3, QStringLiteral("c"), 100, 200,
                                          QStringLiteral("third"), 3000));
    // Другой диалог не должен попадать в выборку.
    m_store->saveMessage(300, textMessage(4, QStringLiteral("d"), 100, 300,
                                          QStringLiteral("other"), 1500));

    const QList<ChatMessage> dialog = m_store->loadDialog(200);
    QCOMPARE(dialog.size(), 3);
    QCOMPARE(dialog.at(0).body, QStringLiteral("first"));
    QCOMPARE(dialog.at(1).body, QStringLiteral("second"));
    QCOMPARE(dialog.at(2).body, QStringLiteral("third"));
    QCOMPARE(dialog.at(2).fromUin, 100);
    QCOMPARE(dialog.at(2).toUin, 200);
}

void LocalStoreTest::upsertsServerIdAndFlags()
{
    ChatMessage message = textMessage(0, QStringLiteral("client-1"), 100, 200,
                                      QStringLiteral("hello"), 5000);
    m_store->saveMessage(200, message);

    message.serverId = 42;
    message.delivered = true;
    message.read = true;
    m_store->saveMessage(200, message);

    QList<ChatMessage> dialog = m_store->loadDialog(200);
    QCOMPARE(dialog.size(), 1);
    QCOMPARE(dialog.first().serverId, 42);
    QVERIFY(dialog.first().delivered);
    QVERIFY(dialog.first().read);

    m_store->markDelivered(200, 42);
    m_store->markRead(200, 42);
    dialog = m_store->loadDialog(200);
    QVERIFY(dialog.first().read);
}

void LocalStoreTest::tracksFileStatus()
{
    ChatMessage message;
    message.clientMsgId = QStringLiteral("file-1");
    message.fromUin = 100;
    message.toUin = 200;
    message.isFile = true;
    message.sentAt = 9000;
    message.file.transferId = 77;
    message.file.filename = QStringLiteral("doc.pdf");
    message.file.size = 1024;
    message.file.status = QStringLiteral("uploading");
    m_store->saveMessage(200, message);

    m_store->updateFileStatus(200, 77, QStringLiteral("completed"),
                             QStringLiteral("/tmp/doc.pdf"));

    const QList<ChatMessage> dialog = m_store->loadDialog(200);
    QCOMPARE(dialog.size(), 1);
    QVERIFY(dialog.first().isFile);
    QCOMPARE(dialog.first().file.transferId, 77);
    QCOMPARE(dialog.first().file.filename, QStringLiteral("doc.pdf"));
    QCOMPARE(dialog.first().file.size, 1024);
    QCOMPARE(dialog.first().file.status, QStringLiteral("completed"));
    QCOMPARE(dialog.first().file.localPath, QStringLiteral("/tmp/doc.pdf"));
}

void LocalStoreTest::limitsDialog()
{
    for (int i = 0; i < 10; ++i) {
        m_store->saveMessage(
            200, textMessage(i + 1, QStringLiteral("m%1").arg(i), 100, 200,
                             QStringLiteral("body %1").arg(i), 1000 + i));
    }

    const QList<ChatMessage> limited = m_store->loadDialog(200, 4);
    QCOMPARE(limited.size(), 4);
    QCOMPARE(limited.first().body, QStringLiteral("body 6"));
    QCOMPARE(limited.last().body, QStringLiteral("body 9"));
}

void LocalStoreTest::ignoresMessagesWithoutClientId()
{
    ChatMessage message =
        textMessage(1, QString(), 100, 200, QStringLiteral("no id"), 1000);
    m_store->saveMessage(200, message);
    QVERIFY(m_store->loadDialog(200).isEmpty());
}

QTEST_GUILESS_MAIN(LocalStoreTest)

#include "tst_local_store.moc"
