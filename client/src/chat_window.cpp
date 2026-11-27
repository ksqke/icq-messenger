#include "icq/client/chat_window.h"

#include "icq/client/chat_model.h"

#include <QCloseEvent>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPointer>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTimeZone>
#include <QUuid>
#include <QVBoxLayout>
#include <QDesktopServices>
#include <QUrl>

namespace icq::client {

namespace {

constexpr int kPadding = 10;
constexpr int kMargin = 12;
constexpr int kSpacing = 4;

QString humanSize(qint64 bytes)
{
    const double value = static_cast<double>(bytes);
    if (bytes < 1024) {
        return QStringLiteral("%1 Б").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 КиБ").arg(value / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 МиБ").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
}

QString timeText(qint64 sentAt)
{
    if (sentAt <= 0) {
        return QStringLiteral("…");
    }
    return QDateTime::fromMSecsSinceEpoch(sentAt, QTimeZone::UTC)
        .toLocalTime()
        .time()
        .toString(QStringLiteral("HH:mm"));
}

QString fileStatus(const ChatMessage& message)
{
    const FileInfo& file = message.file;
    if (file.status == QLatin1String("uploading")) {
        const int percent = file.size > 0
            ? static_cast<int>(file.progress * 100 / file.size)
            : 0;
        return QStringLiteral("отправка %1%").arg(percent);
    }
    if (file.status == QLatin1String("downloading")) {
        const int percent = file.size > 0
            ? static_cast<int>(file.progress * 100 / file.size)
            : 0;
        return QStringLiteral("скачивание %1%").arg(percent);
    }
    if (file.status == QLatin1String("stored")) {
        return QStringLiteral("на сервере");
    }
    if (file.status == QLatin1String("accepted")) {
        return QStringLiteral("принят к скачиванию");
    }
    if (file.status == QLatin1String("completed")) {
        return QStringLiteral("получен");
    }
    if (file.status == QLatin1String("rejected")) {
        return QStringLiteral("отклонён");
    }
    if (file.status == QLatin1String("cancelled")) {
        return QStringLiteral("отменён");
    }
    if (file.status == QLatin1String("failed")) {
        return file.error.isEmpty() ? QStringLiteral("ошибка загрузки")
                                    : QStringLiteral("ошибка: %1").arg(file.error);
    }
    if (file.status == QLatin1String("expired")) {
        return QStringLiteral("срок хранения истёк");
    }
    return file.status;
}

ChatMessage messageFromIndex(const QModelIndex& index)
{
    ChatMessage message;
    message.serverId = index.data(ChatModel::ServerIdRole).toLongLong();
    message.clientMsgId = index.data(ChatModel::ClientMsgIdRole).toString();
    message.fromUin = index.data(ChatModel::FromUinRole).toLongLong();
    message.toUin = index.data(ChatModel::ToUinRole).toLongLong();
    message.body = index.data(ChatModel::BodyRole).toString();
    message.isFile = index.data(ChatModel::IsFileRole).toBool();
    message.sentAt = index.data(ChatModel::SentAtRole).toLongLong();
    message.delivered = index.data(ChatModel::DeliveredRole).toBool();
    message.read = index.data(ChatModel::ReadRole).toBool();
    message.file.transferId = index.data(ChatModel::TransferIdRole).toLongLong();
    message.file.filename = index.data(ChatModel::FileNameRole).toString();
    message.file.size = index.data(ChatModel::FileSizeRole).toLongLong();
    message.file.status = index.data(ChatModel::FileStatusRole).toString();
    message.file.progress = index.data(ChatModel::FileProgressRole).toLongLong();
    return message;
}

} // namespace

MessageDelegate::MessageDelegate(qint64 selfUin, QString peerName,
                                 QObject* parent)
    : QStyledItemDelegate(parent)
    , m_selfUin(selfUin)
    , m_peerName(std::move(peerName))
{
}

QSize MessageDelegate::measure(const QStyleOptionViewItem& option,
                               const QModelIndex& index) const
{
    const ChatMessage message = messageFromIndex(index);
    const bool isFile = message.isFile;
    const QString body = message.body;
    const QString filename = message.file.filename;
    const qint64 size = message.file.size;

    const int available = option.widget
        ? option.widget->width() - 2 * kMargin
        : 480;
    const int maxBubble = qMax(180, static_cast<int>(available * 0.72));

    QFont bodyFont = option.font;
    QFont metaFont = option.font;
    metaFont.setPointSizeF(qMax(7.0, option.font.pointSizeF() - 1.5));

    const QFontMetrics bodyMetrics(bodyFont);
    const QFontMetrics metaMetrics(metaFont);

    const QString primary =
        isFile ? QStringLiteral("📎 ") + filename : body;
    const QString secondary = isFile
        ? QStringLiteral("%1 · %2").arg(humanSize(size), fileStatus(message))
        : QString();

    const int primaryWidth = bodyMetrics.boundingRect(
        QRect(0, 0, maxBubble, 10000),
        Qt::TextWordWrap,
        primary).width();
    const int secondaryWidth = secondary.isEmpty()
        ? 0
        : metaMetrics.horizontalAdvance(secondary);

    const int bubbleWidth = qMin(maxBubble,
                                 qMax(primaryWidth, secondaryWidth)
                                     + 2 * kPadding);

    const int primaryHeight = bodyMetrics.boundingRect(
        QRect(0, 0, bubbleWidth - 2 * kPadding, 10000),
        Qt::TextWordWrap,
        primary).height();
    const int metaHeight = metaMetrics.height();
    const int secondaryHeight =
        secondary.isEmpty() ? 0 : metaMetrics.height() + 2;

    // Высота должна совпадать с тем, что рисует paint(): пузырь плюс отступы.
    const int bubbleHeight = metaHeight + 2 + primaryHeight + secondaryHeight
        + 2 * kPadding;
    const int height = kSpacing + bubbleHeight + kPadding + kSpacing;
    return QSize(available, height);
}

QSize MessageDelegate::sizeHint(const QStyleOptionViewItem& option,
                                const QModelIndex& index) const
{
    return measure(option, index);
}

void MessageDelegate::paint(QPainter* painter,
                            const QStyleOptionViewItem& option,
                            const QModelIndex& index) const
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    const ChatMessage message = messageFromIndex(index);
    const bool own = message.fromUin == m_selfUin;
    const bool isFile = message.isFile;
    const QString body = message.body;
    const QString filename = message.file.filename;
    const qint64 size = message.file.size;
    const qint64 sentAt = message.sentAt;
    const bool delivered = message.delivered;
    const bool read = message.read;

    const int available = option.widget
        ? option.widget->width() - 2 * kMargin
        : option.rect.width() - 2 * kMargin;
    const int maxBubble = qMax(180, static_cast<int>(available * 0.72));

    QFont bodyFont = option.font;
    QFont metaFont = option.font;
    metaFont.setPointSizeF(qMax(7.0, option.font.pointSizeF() - 1.5));

    const QFontMetrics bodyMetrics(bodyFont);
    const QFontMetrics metaMetrics(metaFont);

    const QString primary = isFile
        ? QStringLiteral("📎 ") + filename
        : body;
    const QString secondary =
        isFile ? QStringLiteral("%1 · %2").arg(humanSize(size),
                                               fileStatus(message))
               : QString();

    const int primaryWidth = bodyMetrics.boundingRect(
        QRect(0, 0, maxBubble, 10000), Qt::TextWordWrap, primary).width();
    const int secondaryWidth = secondary.isEmpty()
        ? 0
        : metaMetrics.horizontalAdvance(secondary);
    const int bubbleWidth =
        qMin(maxBubble, qMax(primaryWidth, secondaryWidth) + 2 * kPadding);

    const int primaryHeight = bodyMetrics.boundingRect(
        QRect(0, 0, bubbleWidth - 2 * kPadding, 10000),
        Qt::TextWordWrap, primary).height();
    const int metaHeight = metaMetrics.height();
    const int secondaryHeight =
        secondary.isEmpty() ? 0 : metaMetrics.height() + 2;

    const int bubbleHeight = metaHeight + 2 + primaryHeight
        + secondaryHeight + 2 * kPadding;

    const int x = own ? option.rect.right() - kMargin - bubbleWidth
                      : option.rect.left() + kMargin;
    const int y = option.rect.top() + kSpacing;

    const QRect bubble(x, y,
                       bubbleWidth + 2 * kPadding,
                       bubbleHeight + kPadding);
    const QRect content(x + kPadding, y + kPadding,
                        bubbleWidth, bubbleHeight);

    QColor background = own ? QColor(0xd8, 0xf0, 0xc8)
                            : QColor(0xff, 0xff, 0xff);
    QColor border = own ? QColor(0xb9, 0xdd, 0xa6)
                        : QColor(0xdc, 0xdf, 0xe3);
    if (isFile && message.file.status == QLatin1String("failed")) {
        background = QColor(0xfd, 0xe7, 0xe6);
        border = QColor(0xf0, 0xb8, 0xb4);
    }

    painter->setPen(QPen(border, 1));
    painter->setBrush(background);
    painter->drawRoundedRect(bubble, 8, 8);

    // Строка метаданных: имя и время.
    QString meta = own ? QStringLiteral("Вы") : m_peerName;
    meta += QStringLiteral(" · ") + timeText(sentAt);
    if (own) {
        if (read) {
            meta += QStringLiteral("  ✓✓");
        } else if (delivered) {
            meta += QStringLiteral("  ✓");
        } else {
            meta += QStringLiteral("  🕓");
        }
    }

    painter->setFont(metaFont);
    painter->setPen(QColor(0x6b, 0x72, 0x80));
    painter->drawText(
        QRect(content.left(), content.top(), content.width(), metaHeight),
        Qt::AlignLeft | Qt::AlignVCenter, meta);

    painter->setFont(bodyFont);
    painter->setPen(QColor(0x1d, 0x1f, 0x24));
    const QRect textRect(content.left(),
                         content.top() + metaHeight + 2,
                         content.width(), primaryHeight);
    if (isFile) {
        QFont bold = bodyFont;
        bold.setBold(true);
        painter->setFont(bold);
    }
    painter->drawText(textRect, Qt::TextWordWrap | Qt::AlignLeft
                                    | Qt::AlignTop, primary);

    if (!secondary.isEmpty()) {
        painter->setFont(metaFont);
        painter->setPen(QColor(0x5c, 0x63, 0x70));
        painter->drawText(
            QRect(content.left(), textRect.bottom() + 2, content.width(),
                  secondaryHeight),
            Qt::AlignLeft | Qt::AlignTop, secondary);
    }

    painter->restore();
}

ChatWindow::ChatWindow(qint64 selfUin, qint64 peerUin, const QString& title,
                       QWidget* parent)
    : QWidget(parent, Qt::Window)
    , m_selfUin(selfUin)
    , m_peerUin(peerUin)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(760, 620);

    m_model = new ChatModel(this);

    m_title = new QLabel(title, this);
    QFont titleFont = m_title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 1.0);
    m_title->setFont(titleFont);

    m_status = new QLabel(QStringLiteral("…"), this);
    m_status->setStyleSheet(QStringLiteral("color: #5c6370;"));

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->addWidget(m_title);
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_status);

    m_view = new QListView(this);
    m_view->setModel(m_model);
    m_view->setItemDelegate(
        new MessageDelegate(m_selfUin, title, m_view));
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->setUniformItemSizes(false);
    m_view->setWordWrap(true);
    m_view->setSpacing(2);

    m_banner = new QLabel(this);
    m_banner->setVisible(false);
    m_banner->setWordWrap(true);

    m_input = new QPlainTextEdit(this);
    m_input->setPlaceholderText(
        QStringLiteral("Сообщение…  Enter — отправить, Shift+Enter — новая строка"));
    m_input->setFixedHeight(76);
    m_input->installEventFilter(this);

    m_send = new QPushButton(QStringLiteral("Отправить"), this);
    m_attach = new QPushButton(QStringLiteral("Файл…"), this);
    m_download = new QPushButton(QStringLiteral("Скачать"), this);
    m_reject = new QPushButton(QStringLiteral("Отклонить"), this);
    m_download->setEnabled(false);
    m_reject->setEnabled(false);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_attach);
    buttons->addWidget(m_download);
    buttons->addWidget(m_reject);
    buttons->addStretch(1);
    buttons->addWidget(m_send);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(header);
    layout->addWidget(m_banner);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_input);
    layout->addLayout(buttons);

    connect(m_send, &QPushButton::clicked, this, &ChatWindow::submitText);
    connect(m_attach, &QPushButton::clicked, this, &ChatWindow::chooseFile);
    connect(m_download, &QPushButton::clicked,
            this, &ChatWindow::onDownloadClicked);
    connect(m_reject, &QPushButton::clicked, this, [this]() {
        const int row = selectedRow();
        if (row < 0) {
            return;
        }
        const ChatMessage message = m_model->at(row);
        if (message.isFile && message.fromUin != m_selfUin) {
            emit rejectRequested(message.file.transferId);
        }
    });
    connect(m_view, &QListView::doubleClicked,
            this, &ChatWindow::onActivated);
    connect(m_view->selectionModel(),
            &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex&, const QModelIndex&) {
                updateActions();
            });

    m_input->setFocus();
}

void ChatWindow::setPeerName(const QString& name)
{
    m_title->setText(name);
    setWindowTitle(name);
    if (auto* delegate =
            static_cast<MessageDelegate*>(m_view->itemDelegate())) {
        delegate->setPeerName(name);
    }
}

void ChatWindow::setPeerStatus(const QString& status)
{
    QString text;
    QString color = QStringLiteral("#5c6370");
    if (status == QLatin1String("online")) {
        text = QStringLiteral("в сети");
        color = QStringLiteral("#2ea043");
    } else if (status == QLatin1String("away")) {
        text = QStringLiteral("отошёл");
        color = QStringLiteral("#c08a00");
    } else if (status == QLatin1String("dnd")) {
        text = QStringLiteral("не беспокоить");
        color = QStringLiteral("#d03a2f");
    } else {
        text = QStringLiteral("не в сети");
    }
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(color));
    m_status->setText(text);
}

void ChatWindow::appendMessage(const ChatMessage& message)
{
    m_model->append(message);

    if (message.fromUin != m_selfUin && message.serverId > 0
        && isVisible()) {
        emit readUpTo(message.serverId);
    }

    scrollToBottom();
    updateActions();
}

void ChatWindow::showBanner(const QString& text, bool error)
{
    m_banner->setStyleSheet(
        error ? QStringLiteral("color: #b3261e;") : QString());
    m_banner->setText(text);
    m_banner->setVisible(!text.isEmpty());
}

void ChatWindow::setFileStatus(qint64 transferId, const QString& status)
{
    m_model->setFileStatus(transferId, status);
    updateActions();
}

void ChatWindow::setFileProgress(qint64 transferId, qint64 progress)
{
    m_model->setFileProgress(transferId, progress);
}

void ChatWindow::setFileLocalPath(qint64 transferId, const QString& path)
{
    m_model->setFileLocalPath(transferId, path);
    updateActions();
}

void ChatWindow::setFileError(qint64 transferId, const QString& error)
{
    m_model->setFileError(transferId, error);
    updateActions();
}

void ChatWindow::closeEvent(QCloseEvent* event)
{
    emit closed(m_peerUin);
    QWidget::closeEvent(event);
}

bool ChatWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && !(key->modifiers() & Qt::ShiftModifier)) {
            submitText();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ChatWindow::submitText()
{
    const QString body = m_input->toPlainText().trimmed();
    if (body.isEmpty()) {
        return;
    }
    m_input->clear();
    emit textSubmitted(
        body,
        QUuid::createUuid().toString(QUuid::WithoutBraces));
}

void ChatWindow::chooseFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Отправить файл"), QString(),
        QStringLiteral("Все файлы (*)"));
    if (path.isEmpty()) {
        return;
    }
    emit fileSubmitted(path,
                       QUuid::createUuid().toString(QUuid::WithoutBraces));
}

int ChatWindow::selectedRow() const
{
    const QModelIndexList selected = m_view->selectionModel()->selectedRows();
    if (selected.isEmpty()) {
        return -1;
    }
    return selected.first().row();
}

void ChatWindow::onActivated(const QModelIndex& index)
{
    if (!index.isValid()) {
        return;
    }
    const ChatMessage message = m_model->at(index.row());
    if (!message.isFile) {
        return;
    }
    if (!message.file.localPath.isEmpty()
        && QFileInfo::exists(message.file.localPath)) {
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(message.file.localPath));
        return;
    }
    if (message.fromUin != m_selfUin
        && message.file.status == QLatin1String("stored")) {
        emit downloadRequested(message.file.transferId, message.file.filename,
                               message.file.size, message.file.sha256);
    }
}

void ChatWindow::onDownloadClicked()
{
    const int row = selectedRow();
    if (row < 0) {
        return;
    }
    onActivated(m_model->index(row, 0));
}

void ChatWindow::updateActions()
{
    const int row = selectedRow();
    if (row < 0) {
        m_download->setEnabled(false);
        m_reject->setEnabled(false);
        return;
    }

    const ChatMessage message = m_model->at(row);
    const bool incoming = message.fromUin != m_selfUin;

    m_download->setEnabled(
        message.isFile && incoming
        && (message.file.status == QLatin1String("stored")
            || (!message.file.localPath.isEmpty()
                && QFileInfo::exists(message.file.localPath))));
    m_reject->setEnabled(message.isFile && incoming
                         && message.file.status
                                == QLatin1String("stored"));
}

void ChatWindow::scrollToBottom()
{
    QPointer<QScrollBar> bar = m_view->verticalScrollBar();
    QMetaObject::invokeMethod(
        this,
        [bar]() {
            if (bar) {
                bar->setValue(bar->maximum());
            }
        },
        Qt::QueuedConnection);
}

} // namespace icq::client
