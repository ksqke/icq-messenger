#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTabWidget;

namespace icq::client {

// Окно входа и регистрации.
class LoginDialog : public QDialog
{
    Q_OBJECT

public:
    explicit LoginDialog(QWidget* parent = nullptr);

    void setBusy(bool busy);
    void showError(const QString& message);
    void showInfo(const QString& message);

signals:
    void loginRequested(const QString& host, quint16 port, qint64 uin,
                        const QString& password);
    void registerRequested(const QString& host, quint16 port,
                           const QString& nickname, const QString& password);

private slots:
    void submitLogin();
    void submitRegister();
    void onTabChanged(int index);

private:
    bool readEndpoint(QString* host, quint16* port);

    QTabWidget* m_tabs = nullptr;
    QLineEdit* m_host = nullptr;
    QSpinBox* m_port = nullptr;
    QLineEdit* m_loginUin = nullptr;
    QLineEdit* m_loginPassword = nullptr;
    QLineEdit* m_registerNickname = nullptr;
    QLineEdit* m_registerPassword = nullptr;
    QLineEdit* m_registerRepeat = nullptr;
    QPushButton* m_loginButton = nullptr;
    QPushButton* m_registerButton = nullptr;
    QLabel* m_status = nullptr;
    QProgressBar* m_progress = nullptr;
};

} // namespace icq::client
