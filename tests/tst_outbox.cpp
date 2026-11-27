#include <QtTest>

#include "icq/client/outbox.h"

using icq::client::Outbox;

class OutboxTest : public QObject
{
    Q_OBJECT

private slots:
    void enqueueDeduplicates();
    void takeAllClearsAndKeepsOrder();
    void rejectsEmptyClientId();
    void storesFileItems();
};

void OutboxTest::enqueueDeduplicates()
{
    Outbox outbox;
    QVERIFY(outbox.enqueue(Outbox::Item{1, QStringLiteral("a"), QStringLiteral("hi"), {}, false}));
    QVERIFY(!outbox.enqueue(Outbox::Item{1, QStringLiteral("a"), QStringLiteral("hi again"), {}, false}));
    QCOMPARE(outbox.size(), 1);
    QCOMPARE(outbox.items().first().body, QStringLiteral("hi"));
}

void OutboxTest::takeAllClearsAndKeepsOrder()
{
    Outbox outbox;
    QVERIFY(outbox.enqueue({1, QStringLiteral("a"), QStringLiteral("one"), {}, false}));
    QVERIFY(outbox.enqueue({2, QStringLiteral("b"), QStringLiteral("two"), {}, false}));
    QVERIFY(outbox.enqueue({3, QStringLiteral("c"), QStringLiteral("three"), {}, false}));

    const QList<Outbox::Item> items = outbox.takeAll();
    QCOMPARE(items.size(), 3);
    QCOMPARE(items.at(0).clientMsgId, QStringLiteral("a"));
    QCOMPARE(items.at(1).clientMsgId, QStringLiteral("b"));
    QCOMPARE(items.at(2).clientMsgId, QStringLiteral("c"));
    QVERIFY(outbox.isEmpty());

    // После опустошения тот же id можно поставить снова.
    QVERIFY(outbox.enqueue({2, QStringLiteral("b"), QStringLiteral("two"), {}, false}));
    QCOMPARE(outbox.size(), 1);
}

void OutboxTest::rejectsEmptyClientId()
{
    Outbox outbox;
    QVERIFY(!outbox.enqueue({1, QString(), QStringLiteral("x"), {}, false}));
    QVERIFY(outbox.isEmpty());
}

void OutboxTest::storesFileItems()
{
    Outbox outbox;
    QVERIFY(outbox.enqueue(
        {7, QStringLiteral("f-1"), {}, QStringLiteral("/tmp/a.bin"), true}));
    const Outbox::Item item = outbox.items().first();
    QVERIFY(item.isFile);
    QCOMPARE(item.filePath, QStringLiteral("/tmp/a.bin"));
    QCOMPARE(item.peerUin, 7);
}

QTEST_APPLESS_MAIN(OutboxTest)

#include "tst_outbox.moc"
