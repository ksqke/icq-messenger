#pragma once

#include <QMainWindow>

class QComboBox;
class QLabel;
class QListView;
class QPushButton;

namespace icq::client {

class ContactListModel;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(qint64 selfUin, const QString& nickname,
               QWidget* parent = nullptr);

    ContactListModel* contacts() const { return m_model; }

    void setSelfStatus(const QString& status);
    void setConnectionState(const QString& text, bool connected);
    void showBanner(const QString& text, bool error = false);
    void selectContact(qint64 uin);

signals:
    void statusChangeRequested(const QString& status);
    void addContactRequested(qint64 uin, const QString& alias);
    void removeContactRequested(qint64 uin);
    void blockChangeRequested(qint64 uin, bool blocked);
    void renameContactRequested(qint64 uin, const QString& alias);
    void chatRequested(qint64 uin);
    void logoutRequested();
    void refreshRequested();

private slots:
    void onStatusChanged(int index);
    void openChat();
    void addContact();
    void removeContact();
    void toggleBlock();

private:
    void updateBlockAction();
    qint64 selectedUin() const;

    qint64 m_selfUin = 0;
    ContactListModel* m_model = nullptr;
    QListView* m_view = nullptr;
    QComboBox* m_status = nullptr;
    QLabel* m_self = nullptr;
    QLabel* m_connection = nullptr;
    QLabel* m_banner = nullptr;
    QPushButton* m_chatButton = nullptr;
    QPushButton* m_blockButton = nullptr;
    QPushButton* m_removeButton = nullptr;
    bool m_updatingStatus = false;
};

} // namespace icq::client
