#pragma once

#include <QWidget>

#include <QStyledItemDelegate>

#include "icq/client/types.h"

class QCloseEvent;
class QLabel;
class QLineEdit;
class QListView;
class QPainter;
class QPlainTextEdit;
class QPushButton;

namespace icq::client {

class ChatModel;

// Рисует сообщения как пузыри: свои справа, чужие слева.
class MessageDelegate : public QStyledItemDelegate
{
public:
    MessageDelegate(qint64 selfUin, QString peerName, QObject* parent = nullptr);

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;

    void setPeerName(const QString& name) { m_peerName = name; }

private:
    QSize measure(const QStyleOptionViewItem& option,
                  const QModelIndex& index) const;

    qint64 m_selfUin = 0;
    QString m_peerName;
};

class ChatWindow : public QWidget
{
    Q_OBJECT

public:
    ChatWindow(qint64 selfUin, qint64 peerUin, const QString& title,
               QWidget* parent = nullptr);

    qint64 peerUin() const { return m_peerUin; }
    ChatModel* model() const { return m_model; }

    void setPeerName(const QString& name);
    void setPeerStatus(const QString& status);

    void appendMessage(const ChatMessage& message);
    void showBanner(const QString& text, bool error = false);

    void setFileStatus(qint64 transferId, const QString& status);
    void setFileProgress(qint64 transferId, qint64 progress);
    void setFileLocalPath(qint64 transferId, const QString& path);
    void setFileError(qint64 transferId, const QString& error);

signals:
    void textSubmitted(const QString& body, const QString& clientMsgId);
    void fileSubmitted(const QString& path, const QString& clientMsgId);
    void downloadRequested(qint64 transferId, const QString& filename,
                           qint64 size, const QString& sha256);
    void rejectRequested(qint64 transferId);
    void readUpTo(qint64 serverId);
    void closed(qint64 peerUin);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void submitText();
    void chooseFile();
    void onActivated(const QModelIndex& index);
    void onDownloadClicked();
    void updateActions();

private:
    int selectedRow() const;
    void scrollToBottom();

    qint64 m_selfUin = 0;
    qint64 m_peerUin = 0;
    ChatModel* m_model = nullptr;
    QListView* m_view = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton* m_send = nullptr;
    QPushButton* m_attach = nullptr;
    QPushButton* m_download = nullptr;
    QPushButton* m_reject = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_banner = nullptr;
};

} // namespace icq::client
