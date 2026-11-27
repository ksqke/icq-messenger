#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonObject>
#include <QLabel>
#include <QListView>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>

#include <memory>

#include "icq/client/app_controller.h"
#include "icq/client/chat_model.h"
#include "icq/client/chat_window.h"
#include "icq/client/client_link.h"
#include "icq/client/contact_list_model.h"
#include "icq/client/login_dialog.h"
#include "icq/client/main_window.h"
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

using icq::client::AppController;
using icq::client::ChatWindow;
using icq::client::ClientLink;
using icq::client::ContactListModel;
using icq::client::LoginDialog;
using icq::client::MainWindow;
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

template <typename T>
T* findWindow()
{
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* window = qobject_cast<T*>(widget)) {
            if (window->isVisible()) {
                return window;
            }
        }
    }
    return nullptr;
}

bool anyLabelContains(QWidget* root, const QString& text)
{
    for (QLabel* label : root->findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(text)) {
            return true;
        }
    }
    return false;
}

template <typename T>
T* waitForWindow(int timeoutMs = 10'000)
{
    T* window = nullptr;
    for (int waited = 0; waited < timeoutMs && !window; waited += 50) {
        QTest::qWait(50);
        window = findWindow<T>();
    }
    return window;
}

} // namespace

class ClientGuiTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void loginAndReceiveMessage();

private:
    QTemporaryDir m_dir;
    Database* m_db = nullptr;
    std::unique_ptr<Server> m_server;
    quint16 m_port = 0;
    qint64 m_ginaUin = 0;
    qint64 m_hankUin = 0;
};

void ClientGuiTest::initTestCase()
{
    QVERIFY(m_dir.isValid());

    // Не трогаем настоящий каталог истории пользователя.
    qputenv("XDG_DATA_HOME", m_dir.filePath(QStringLiteral("xdg")).toUtf8());

    QString error;
    QTcpServer probe;
    QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
    const quint16 port = probe.serverPort();
    probe.close();

    ServerConfig config = ServerConfig::defaults();
    config.host = QStringLiteral("127.0.0.1");
    config.port = port;
    config.databasePath = m_dir.filePath(QStringLiteral("gui.db"));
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

    // Готовим двух пользователей и контакт gina → hank.
    ClientLink setup;
    setup.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(setup.isConnected());

    const RpcReply gina = call(
        setup, QStringLiteral("auth.register"),
        QJsonObject{{QStringLiteral("nickname"), QStringLiteral("Gina")},
                    {QStringLiteral("password"),
                     QStringLiteral("password123")}});
    QVERIFY2(gina.ok, qPrintable(gina.errorMessage));
    m_ginaUin = static_cast<qint64>(
        gina.payload.value(QStringLiteral("uin")).toDouble());

    const RpcReply hank = call(
        setup, QStringLiteral("auth.register"),
        QJsonObject{{QStringLiteral("nickname"), QStringLiteral("Hank")},
                    {QStringLiteral("password"),
                     QStringLiteral("password456")}});
    QVERIFY2(hank.ok, qPrintable(hank.errorMessage));
    m_hankUin = static_cast<qint64>(
        hank.payload.value(QStringLiteral("uin")).toDouble());

    QVERIFY(call(setup, QStringLiteral("auth.login"),
                 loginPayload(m_ginaUin, QStringLiteral("password123")))
                .ok);
    QVERIFY(call(setup, QStringLiteral("contacts.add"),
                 QJsonObject{{QStringLiteral("uin"),
                              static_cast<double>(m_hankUin)},
                             {QStringLiteral("alias"),
                              QStringLiteral("Hanky")}})
                .ok);
    QVERIFY(call(setup, QStringLiteral("auth.logout")).ok);
    setup.disconnectFromServer();
}

void ClientGuiTest::cleanupTestCase()
{
    if (m_server) {
        m_server->stop();
        m_server.reset();
    }
    delete m_db;
    m_db = nullptr;
}

void ClientGuiTest::loginAndReceiveMessage()
{
    AppController controller;
    controller.start();

    QPointer<LoginDialog> login = waitForWindow<LoginDialog>();
    QVERIFY(login);

    login->findChild<QSpinBox*>()->setValue(static_cast<int>(m_port));

    const QList<QLineEdit*> edits = login->findChildren<QLineEdit*>();
    QVERIFY(edits.size() >= 3);
    QLineEdit* hostEdit = edits.at(0);
    QCOMPARE(hostEdit->text(), QStringLiteral("127.0.0.1"));

    // Вкладка входа: UIN узнаём по подсказке, пароль — сосед по вкладке.
    QLineEdit* uinEdit = nullptr;
    for (QLineEdit* edit : edits) {
        if (edit->placeholderText().contains(QStringLiteral("123456"))) {
            uinEdit = edit;
            break;
        }
    }
    QVERIFY(uinEdit);

    QLineEdit* passwordEdit = nullptr;
    const QList<QLineEdit*> loginTabEdits =
        uinEdit->parentWidget()->findChildren<QLineEdit*>();
    for (QLineEdit* edit : loginTabEdits) {
        if (edit != uinEdit && edit->echoMode() == QLineEdit::Password) {
            passwordEdit = edit;
            break;
        }
    }
    QVERIFY(passwordEdit);

    uinEdit->setText(QString::number(m_ginaUin));
    passwordEdit->setText(QStringLiteral("password123"));
    QMetaObject::invokeMethod(login, "submitLogin");

    MainWindow* main = waitForWindow<MainWindow>();
    if (!main) {
        for (QLabel* label : login->findChildren<QLabel*>()) {
            if (!label->text().isEmpty()) {
                qWarning() << "dialog label:" << label->text();
            }
        }
        qWarning() << "login visible:" << login->isVisible()
                   << "busy:" << login->isEnabled();
    }
    QVERIFY(main);

    ContactListModel* contacts = main->contacts();
    QCOMPARE(contacts->rowCount(), 1);
    QCOMPARE(contacts->contactAt(0).uin, m_hankUin);
    QCOMPARE(contacts->contactAt(0).alias, QStringLiteral("Hanky"));
    QCOMPARE(contacts->contactAt(0).status, QStringLiteral("offline"));

    // Второй пользователь пишет через реальный сокет.
    ClientLink hank;
    hank.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(hank.isConnected());
    QVERIFY(call(hank, QStringLiteral("auth.login"),
                 loginPayload(m_hankUin, QStringLiteral("password456")))
                .ok);
    QTRY_COMPARE_WITH_TIMEOUT(contacts->contactAt(0).status,
                              QStringLiteral("online"), 5'000);
    QVERIFY(call(hank, QStringLiteral("messages.send"),
                 QJsonObject{{QStringLiteral("to_uin"),
                              static_cast<double>(m_ginaUin)},
                             {QStringLiteral("client_msg_id"),
                              QStringLiteral("gui-1")},
                             {QStringLiteral("body"),
                              QStringLiteral("hello from Hank")}})
                .ok);

    ChatWindow* chat = waitForWindow<ChatWindow>();
    QVERIFY(chat);
    QPointer<ChatWindow> chatGuard(chat);
    QTRY_COMPARE(chat->model()->count(), 1);

    const auto message = chat->model()->at(0);
    QCOMPARE(message.body, QStringLiteral("hello from Hank"));
    QCOMPARE(message.fromUin, m_hankUin);
    QVERIFY(message.serverId > 0);

    // Отправка из UI: вводим текст и жмём Enter в поле ввода.
    QVERIFY(chat);
    auto* input = chat->findChild<QPlainTextEdit*>();
    QVERIFY(input);
    input->setPlainText(QStringLiteral("hi Hank"));
    QTest::keyClick(input, Qt::Key_Return);

    QTRY_VERIFY_WITH_TIMEOUT(chat->model()->count() >= 2, 5'000);
    bool foundOwn = false;
    for (int i = 0; i < chat->model()->count(); ++i) {
        const auto own = chat->model()->at(i);
        if (own.body == QStringLiteral("hi Hank") && own.fromUin == m_ginaUin) {
            foundOwn = true;
        }
    }
    QVERIFY(foundOwn);

    // Скриншоты для ручной проверки вёрстки (включаются переменной среды).
    const QString shotDir =
        QString::fromUtf8(qgetenv("ICQ_TEST_SCREENSHOT_DIR"));
    if (!shotDir.isEmpty()) {
        QDir().mkpath(shotDir);
        main->grab().save(QDir(shotDir).filePath(QStringLiteral("main.png")));
        chat->grab().save(QDir(shotDir).filePath(QStringLiteral("chat.png")));
    }

    // --- Обрыв связи и автоматическое переподключение ---
    QString reconnectError;
    hank.disconnectFromServer();
    m_server->stop();

    QVERIFY(QTest::qWaitFor(
        [main]() {
            return anyLabelContains(main, QStringLiteral("Переподключение"));
        },
        10'000));

    QVERIFY2(m_server->start(&reconnectError), qPrintable(reconnectError));

    QVERIFY(QTest::qWaitFor(
        [main]() {
            return anyLabelContains(main, QStringLiteral("подключено"));
        },
        20'000));

    // После восстановления сессии чат по-прежнему работает.
    ClientLink hankAgain;
    hankAgain.connectToServer(QStringLiteral("127.0.0.1"), m_port);
    QTRY_VERIFY(hankAgain.isConnected());
    QVERIFY(call(hankAgain, QStringLiteral("auth.login"),
                 loginPayload(m_hankUin, QStringLiteral("password456")))
                .ok);
    QVERIFY(call(hankAgain, QStringLiteral("messages.send"),
                 QJsonObject{{QStringLiteral("to_uin"),
                              static_cast<double>(m_ginaUin)},
                             {QStringLiteral("client_msg_id"),
                              QStringLiteral("gui-2")},
                             {QStringLiteral("body"),
                              QStringLiteral("still here?")}})
                .ok);

    QTRY_COMPARE(chat->model()->count(), 3);

    call(hankAgain, QStringLiteral("auth.logout"));
    hankAgain.disconnectFromServer();

    // --- Локальная история: чат открывается из кэша ---
    chat->close();
    QTRY_VERIFY(chatGuard.isNull());

    auto* view = main->findChild<QListView*>();
    QVERIFY(view);
    QVERIFY(view->model()->rowCount() >= 1);
    const QModelIndex first = view->model()->index(0, 0);
    view->setCurrentIndex(first);
    QMetaObject::invokeMethod(main, "openChat");

    ChatWindow* reopened = waitForWindow<ChatWindow>();
    QVERIFY(reopened);
    QTRY_COMPARE(reopened->model()->count(), 3);
    QCOMPARE(reopened->model()->at(0).body, QStringLiteral("hello from Hank"));
    QCOMPARE(reopened->model()->at(2).body, QStringLiteral("still here?"));

    reopened->close();
    QTest::qWait(50);
    main->close();
    if (login) {
        login->close();
    }
}

QTEST_MAIN(ClientGuiTest)

#include "tst_client_gui.moc"
