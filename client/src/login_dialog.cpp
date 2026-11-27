#include "icq/client/login_dialog.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace icq::client {

LoginDialog::LoginDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("ICQ — вход"));
    setModal(true);

    m_host = new QLineEdit(QStringLiteral("127.0.0.1"), this);
    m_port = new QSpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(5555);

    auto* endpoint = new QWidget(this);
    auto* endpointLayout = new QHBoxLayout(endpoint);
    endpointLayout->setContentsMargins(0, 0, 0, 0);
    endpointLayout->addWidget(new QLabel(QStringLiteral("Сервер:"), this));
    endpointLayout->addWidget(m_host, 1);
    endpointLayout->addWidget(new QLabel(QStringLiteral("Порт:"), this));
    endpointLayout->addWidget(m_port);

    // Вход.
    auto* loginTab = new QWidget(this);
    auto* loginLayout = new QFormLayout(loginTab);

    m_loginUin = new QLineEdit(loginTab);
    m_loginUin->setPlaceholderText(QStringLiteral("например 123456"));
    m_loginUin->setValidator(
        new QRegularExpressionValidator(
            QRegularExpression(QStringLiteral("\\d{6,9}")), m_loginUin));
    m_loginPassword = new QLineEdit(loginTab);
    m_loginPassword->setEchoMode(QLineEdit::Password);

    m_loginButton = new QPushButton(QStringLiteral("Войти"), loginTab);
    m_loginButton->setDefault(true);

    loginLayout->addRow(QStringLiteral("UIN:"), m_loginUin);
    loginLayout->addRow(QStringLiteral("Пароль:"), m_loginPassword);
    loginLayout->addRow(m_loginButton);

    // Регистрация.
    auto* registerTab = new QWidget(this);
    auto* registerLayout = new QFormLayout(registerTab);

    m_registerNickname = new QLineEdit(registerTab);
    m_registerNickname->setMaxLength(64);
    m_registerNickname->setPlaceholderText(QStringLiteral("как вас называть"));
    m_registerPassword = new QLineEdit(registerTab);
    m_registerPassword->setEchoMode(QLineEdit::Password);
    m_registerRepeat = new QLineEdit(registerTab);
    m_registerRepeat->setEchoMode(QLineEdit::Password);

    m_registerButton =
        new QPushButton(QStringLiteral("Создать аккаунт"), registerTab);

    registerLayout->addRow(QStringLiteral("Никнейм:"), m_registerNickname);
    registerLayout->addRow(QStringLiteral("Пароль:"), m_registerPassword);
    registerLayout->addRow(QStringLiteral("Повтор:"), m_registerRepeat);
    registerLayout->addRow(m_registerButton);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(loginTab, QStringLiteral("Вход"));
    m_tabs->addTab(registerTab, QStringLiteral("Регистрация"));

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(32);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setVisible(false);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(endpoint);
    layout->addWidget(m_tabs);
    layout->addWidget(m_status);
    layout->addWidget(m_progress);

    connect(m_tabs, &QTabWidget::currentChanged,
            this, &LoginDialog::onTabChanged);
    connect(m_loginButton, &QPushButton::clicked,
            this, &LoginDialog::submitLogin);
    connect(m_registerButton, &QPushButton::clicked,
            this, &LoginDialog::submitRegister);
    connect(m_loginPassword, &QLineEdit::returnPressed,
            this, &LoginDialog::submitLogin);
    connect(m_registerRepeat, &QLineEdit::returnPressed,
            this, &LoginDialog::submitRegister);
}

void LoginDialog::setBusy(bool busy)
{
    m_progress->setVisible(busy);
    m_tabs->setEnabled(!busy);
    m_host->setEnabled(!busy);
    m_port->setEnabled(!busy);
}

void LoginDialog::showError(const QString& message)
{
    m_status->setStyleSheet(QStringLiteral("color: #b3261e;"));
    m_status->setText(message);
}

void LoginDialog::showInfo(const QString& message)
{
    m_status->setStyleSheet(QStringLiteral("color: #1a5fb4;"));
    m_status->setText(message);
}

void LoginDialog::onTabChanged(int index)
{
    m_status->clear();
    if (index == 0) {
        m_loginPassword->setFocus();
    } else {
        m_registerNickname->setFocus();
    }
}

bool LoginDialog::readEndpoint(QString* host, quint16* port)
{
    const QString trimmed = m_host->text().trimmed();
    if (trimmed.isEmpty()) {
        showError(QStringLiteral("Укажите адрес сервера."));
        return false;
    }
    *host = trimmed;
    *port = static_cast<quint16>(m_port->value());
    return true;
}

void LoginDialog::submitLogin()
{
    QString host;
    quint16 port = 0;
    if (!readEndpoint(&host, &port)) {
        return;
    }

    const QString uinText = m_loginUin->text().trimmed();
    bool ok = false;
    const qint64 uin = uinText.toLongLong(&ok);
    if (!ok || uin < 100'000 || uin > 999'999'999) {
        showError(QStringLiteral("UIN — это число от 100000 до 999999999."));
        m_loginUin->setFocus();
        return;
    }
    if (m_loginPassword->text().isEmpty()) {
        showError(QStringLiteral("Введите пароль."));
        m_loginPassword->setFocus();
        return;
    }

    emit loginRequested(host, port, uin, m_loginPassword->text());
}

void LoginDialog::submitRegister()
{
    QString host;
    quint16 port = 0;
    if (!readEndpoint(&host, &port)) {
        return;
    }

    const QString nickname = m_registerNickname->text().trimmed();
    if (nickname.size() < 2) {
        showError(QStringLiteral("Никнейм должен быть не короче 2 символов."));
        m_registerNickname->setFocus();
        return;
    }
    if (m_registerPassword->text().size() < 6) {
        showError(QStringLiteral("Пароль должен быть не короче 6 символов."));
        m_registerPassword->setFocus();
        return;
    }
    if (m_registerPassword->text() != m_registerRepeat->text()) {
        showError(QStringLiteral("Пароли не совпадают."));
        m_registerRepeat->setFocus();
        return;
    }

    emit registerRequested(host, port, nickname, m_registerPassword->text());
}

} // namespace icq::client
