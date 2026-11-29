#include <QtTest>

#include <QDir>
#include <QListView>
#include <QScrollBar>

#include "icq/client/chat_model.h"
#include "icq/client/chat_window.h"

using icq::client::ChatMessage;
using icq::client::ChatWindow;

namespace {

ChatMessage makeMessage(qint64 from, const QString& body, qint64 sentAt)
{
    ChatMessage message;
    message.clientMsgId = QStringLiteral("id-%1").arg(sentAt);
    message.fromUin = from;
    message.toUin = from == 100 ? 200 : 100;
    message.body = body;
    message.sentAt = sentAt;
    return message;
}

} // namespace

class ChatLayoutTest : public QObject
{
    Q_OBJECT

private slots:
    void shortMessageFitsMetaAndText();
    void longMessageWraps();
    void unbrokenTokenWraps();
    void rowsNeverExceedViewport();
    void renderSampleForInspection();
};

void ChatLayoutTest::shortMessageFitsMetaAndText()
{
    ChatWindow window(100, 200, QStringLiteral("Peer"));
    window.resize(760, 620);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    window.appendMessage(makeMessage(100, QStringLiteral("ok"), now));

    auto* view = window.findChild<QListView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->model()->rowCount() == 1);

    const int rowHeight = view->sizeHintForRow(0);
    const QFontMetrics metrics(window.font());

    // Пузырь: отступы, строка метаданных и сам текст.
    QVERIFY2(rowHeight >= 3 * metrics.height(),
             qPrintable(QStringLiteral("too short row: %1").arg(rowHeight)));
}

void ChatLayoutTest::longMessageWraps()
{
    ChatWindow window(100, 200, QStringLiteral("Peer"));
    window.resize(760, 620);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* view = window.findChild<QListView*>();
    QVERIFY(view);
    const QFontMetrics metrics(window.font());

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    window.appendMessage(makeMessage(100, QStringLiteral("ok"), now));
    window.appendMessage(makeMessage(
        200,
        QStringLiteral("Это длинное сообщение, которое обязано переноситься "
                       "на несколько строк и не вылезать за пределы пузыря. ")
            .repeated(4),
        now + 1000));
    QTRY_VERIFY(view->model()->rowCount() == 2);

    const int shortHeight = view->sizeHintForRow(0);
    const int longHeight = view->sizeHintForRow(1);
    QVERIFY2(longHeight > shortHeight + 3 * metrics.height(),
             qPrintable(QStringLiteral("short=%1 long=%2")
                            .arg(shortHeight)
                            .arg(longHeight)));
}

void ChatLayoutTest::unbrokenTokenWraps()
{
    ChatWindow window(100, 200, QStringLiteral("Peer"));
    window.resize(760, 620);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* view = window.findChild<QListView*>();
    QVERIFY(view);
    const QFontMetrics metrics(window.font());

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    window.appendMessage(makeMessage(100, QStringLiteral("ok"), now));
    window.appendMessage(makeMessage(
        200, QString(400, QLatin1Char('x')), now + 1000));
    QTRY_VERIFY(view->model()->rowCount() == 2);

    const int shortHeight = view->sizeHintForRow(0);
    const int longHeight = view->sizeHintForRow(1);
    QVERIFY2(longHeight > shortHeight + 2 * metrics.height(),
             qPrintable(QStringLiteral("unbroken token did not wrap: %1 vs %2")
                            .arg(shortHeight)
                            .arg(longHeight)));
}

void ChatLayoutTest::rowsNeverExceedViewport()
{
    ChatWindow window(100, 200, QStringLiteral("ОченьДлинноеИмяСобеседника"));
    window.resize(400, 480);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* view = window.findChild<QListView*>();
    QVERIFY(view);

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    window.appendMessage(makeMessage(100, QStringLiteral("ok"), now));
    window.appendMessage(makeMessage(200, QString(500, QLatin1Char('y')),
                                     now + 1000));
    QTRY_VERIFY(view->model()->rowCount() == 2);

    for (int row = 0; row < view->model()->rowCount(); ++row) {
        const QRect rect = view->visualRect(view->model()->index(row, 0));
        QVERIFY(rect.height() > 0);
    }

    // Перенос строк обязателен: горизонтальной прокрутки быть не должно.
    QCOMPARE(view->horizontalScrollBar()->maximum(), 0);
    QVERIFY(view->verticalScrollBar()->maximum() >= 0);
}

void ChatLayoutTest::renderSampleForInspection()
{
    const QString shotDir =
        QString::fromUtf8(qgetenv("ICQ_LAYOUT_SCREENSHOT_DIR"));
    if (shotDir.isEmpty()) {
        QSKIP("ICQ_LAYOUT_SCREENSHOT_DIR is not set");
    }

    ChatWindow window(100, 200, QStringLiteral("Peer"));
    window.resize(760, 620);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    window.appendMessage(makeMessage(200, QStringLiteral("ok"), now));
    window.appendMessage(makeMessage(100, QStringLiteral("ok"), now + 1000));
    window.appendMessage(makeMessage(
        200,
        QStringLiteral("Длинное сообщение с пробелами, которое должно "
                       "переноситься на несколько строк, а не обрезаться. ")
            .repeated(3),
        now + 2000));
    window.appendMessage(makeMessage(100, QString(300, QLatin1Char('x')),
                                     now + 3000));
    window.appendMessage(makeMessage(
        200, QStringLiteral("Сообщение вчерашнего дня"), now - 24 * 3600 * 1000));

    // Даём списку разложить элементы.
    QTest::qWait(100);

    QDir().mkpath(shotDir);
    QVERIFY(window.grab().save(
        QDir(shotDir).filePath(QStringLiteral("layout.png"))));
}

QTEST_MAIN(ChatLayoutTest)

#include "tst_chat_layout.moc"
