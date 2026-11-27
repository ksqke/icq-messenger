#include "icq/client/main_window.h"

#include "icq/client/contact_list_model.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

namespace icq::client {

namespace {

// Небольшой диалог добавления контакта.
class AddContactDialog : public QDialog
{
public:
    explicit AddContactDialog(QWidget* parent = nullptr)
        : QDialog(parent)
    {
        setWindowTitle(QStringLiteral("Добавить контакт"));

        m_uin = new QLineEdit(this);
        m_uin->setPlaceholderText(QStringLiteral("UIN, например 123456"));
        m_uin->setValidator(new QRegularExpressionValidator(
            QRegularExpression(QStringLiteral("\\d{6,9}")), m_uin));

        m_alias = new QLineEdit(this);
        m_alias->setPlaceholderText(QStringLiteral("необязательно"));
        m_alias->setMaxLength(64);

        auto* form = new QFormLayout;
        form->addRow(QStringLiteral("UIN:"), m_uin);
        form->addRow(QStringLiteral("Имя:"), m_alias);

        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        auto* layout = new QVBoxLayout(this);
        layout->addLayout(form);
        layout->addWidget(buttons);
    }

    qint64 uin() const { return m_uin->text().toLongLong(); }
    QString alias() const { return m_alias->text().trimmed(); }

private:
    QLineEdit* m_uin = nullptr;
    QLineEdit* m_alias = nullptr;
};

} // namespace

MainWindow::MainWindow(qint64 selfUin, const QString& nickname,
                       QWidget* parent)
    : QMainWindow(parent)
    , m_selfUin(selfUin)
{
    setWindowTitle(QStringLiteral("ICQ — %1 (%2)").arg(nickname).arg(selfUin));
    resize(420, 620);

    m_model = new ContactListModel(this);

    m_self = new QLabel(
        QStringLiteral("%1 · UIN %2").arg(nickname).arg(selfUin), this);
    QFont selfFont = m_self->font();
    selfFont.setBold(true);
    m_self->setFont(selfFont);

    m_status = new QComboBox(this);
    m_status->addItem(QStringLiteral("В сети"), QStringLiteral("online"));
    m_status->addItem(QStringLiteral("Отошёл"), QStringLiteral("away"));
    m_status->addItem(QStringLiteral("Не беспокоить"), QStringLiteral("dnd"));
    m_status->addItem(QStringLiteral("Невидимый"), QStringLiteral("invisible"));

    auto* statusRow = new QHBoxLayout;
    statusRow->addWidget(new QLabel(QStringLiteral("Статус:"), this));
    statusRow->addWidget(m_status, 1);

    m_connection = new QLabel(QStringLiteral("Подключение…"), this);
    m_connection->setStyleSheet(QStringLiteral("color: #5c6370;"));

    m_banner = new QLabel(this);
    m_banner->setWordWrap(true);
    m_banner->setVisible(false);

    m_view = new QListView(this);
    m_view->setModel(m_model);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setUniformItemSizes(true);
    m_view->setSpacing(1);

    m_chatButton = new QPushButton(QStringLiteral("Написать"), this);
    m_chatButton->setEnabled(false);
    auto* addButton = new QPushButton(QStringLiteral("Добавить"), this);
    m_removeButton = new QPushButton(QStringLiteral("Удалить"), this);
    m_removeButton->setEnabled(false);
    m_blockButton = new QPushButton(QStringLiteral("Заблокировать"), this);
    m_blockButton->setEnabled(false);

    auto* actions = new QHBoxLayout;
    actions->addWidget(m_chatButton);
    actions->addWidget(addButton);
    actions->addWidget(m_removeButton);
    actions->addWidget(m_blockButton);

    auto* refreshButton = new QPushButton(QStringLiteral("Обновить"), this);
    auto* logoutButton = new QPushButton(QStringLiteral("Выйти"), this);

    auto* footer = new QHBoxLayout;
    footer->addWidget(m_connection, 1);
    footer->addWidget(refreshButton);
    footer->addWidget(logoutButton);

    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->addWidget(m_self);
    layout->addLayout(statusRow);
    layout->addWidget(m_banner);
    layout->addWidget(m_view, 1);
    layout->addLayout(actions);
    layout->addLayout(footer);
    setCentralWidget(central);

    connect(m_view, &QListView::doubleClicked,
            this, [this](const QModelIndex&) { openChat(); });
    connect(m_view->selectionModel(),
            &QItemSelectionModel::selectionChanged, this, [this]() {
                const bool has = selectedUin() > 0;
                m_chatButton->setEnabled(has);
                m_removeButton->setEnabled(has);
                m_blockButton->setEnabled(has);
                updateBlockAction();
            });
    connect(m_chatButton, &QPushButton::clicked, this, &MainWindow::openChat);
    connect(addButton, &QPushButton::clicked, this, &MainWindow::addContact);
    connect(m_removeButton, &QPushButton::clicked,
            this, &MainWindow::removeContact);
    connect(m_blockButton, &QPushButton::clicked,
            this, &MainWindow::toggleBlock);
    connect(refreshButton, &QPushButton::clicked, this, [this]() {
        emit refreshRequested();
        emit statusChangeRequested(
            m_status->currentData().toString());
    });
    connect(logoutButton, &QPushButton::clicked,
            this, &MainWindow::logoutRequested);
    connect(m_status, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onStatusChanged);
}

void MainWindow::setSelfStatus(const QString& status)
{
    m_updatingStatus = true;
    const int index = m_status->findData(status);
    if (index >= 0) {
        m_status->setCurrentIndex(index);
    }
    m_updatingStatus = false;
}

void MainWindow::setConnectionState(const QString& text, bool connected)
{
    m_connection->setText(text);
    m_connection->setStyleSheet(
        connected ? QStringLiteral("color: #2ea043;")
                  : QStringLiteral("color: #d03a2f;"));
}

void MainWindow::showBanner(const QString& text, bool error)
{
    m_banner->setStyleSheet(
        error ? QStringLiteral("color: #b3261e;") : QString());
    m_banner->setText(text);
    m_banner->setVisible(!text.isEmpty());
}

void MainWindow::selectContact(qint64 uin)
{
    const int row = m_model->rowOf(uin);
    if (row < 0) {
        return;
    }
    m_view->setCurrentIndex(m_model->index(row, 0));
}

void MainWindow::onStatusChanged(int index)
{
    if (m_updatingStatus || index < 0) {
        return;
    }
    emit statusChangeRequested(m_status->itemData(index).toString());
}

qint64 MainWindow::selectedUin() const
{
    const QModelIndexList selected = m_view->selectionModel()->selectedRows();
    if (selected.isEmpty()) {
        return 0;
    }
    return selected.first().data(ContactListModel::UinRole).toLongLong();
}

void MainWindow::openChat()
{
    const qint64 uin = selectedUin();
    if (uin > 0) {
        emit chatRequested(uin);
    }
}

void MainWindow::addContact()
{
    AddContactDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const qint64 uin = dialog.uin();
    if (uin <= 0) {
        QMessageBox::warning(this, QStringLiteral("Добавление контакта"),
                             QStringLiteral("Некорректный UIN."));
        return;
    }
    if (uin == m_selfUin) {
        QMessageBox::warning(this, QStringLiteral("Добавление контакта"),
                             QStringLiteral("Нельзя добавить самого себя."));
        return;
    }
    emit addContactRequested(uin, dialog.alias());
}

void MainWindow::removeContact()
{
    const qint64 uin = selectedUin();
    if (uin <= 0) {
        return;
    }
    const Contact contact = m_model->contactAt(m_model->rowOf(uin));
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Удаление контакта"),
        QStringLiteral("Удалить %1 из списка контактов?")
            .arg(contact.displayName()));
    if (answer == QMessageBox::Yes) {
        emit removeContactRequested(uin);
    }
}

void MainWindow::toggleBlock()
{
    const qint64 uin = selectedUin();
    if (uin <= 0) {
        return;
    }
    const Contact contact = m_model->contactAt(m_model->rowOf(uin));
    emit blockChangeRequested(uin, !contact.blocked);
}

void MainWindow::updateBlockAction()
{
    const qint64 uin = selectedUin();
    if (uin <= 0) {
        m_blockButton->setText(QStringLiteral("Заблокировать"));
        return;
    }
    const Contact contact = m_model->contactAt(m_model->rowOf(uin));
    m_blockButton->setText(contact.blocked ? QStringLiteral("Разблокировать")
                                           : QStringLiteral("Заблокировать"));
}

} // namespace icq::client
