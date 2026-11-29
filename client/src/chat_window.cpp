#include "icq/client/chat_window.h"

#include "icq/client/chat_model.h"

#include <QAbstractItemView>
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
#include <QTextLayout>
#include <QTextOption>
#include <QTimeZone>
#include <QtMath>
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
    const QDateTime moment =
        QDateTime::fromMSecsSinceEpoch(sentAt, QTimeZone::UTC).toLocalTime();
    if (moment.date() == QDate::currentDate()) {
        return moment.time().toString(QStringLiteral("HH:mm"));
    }
    // Для старых сообщений показываем дату, иначе время неоднозначно.
    return moment.toString(QStringLiteral("dd.MM HH:mm"));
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

QFont primaryFont(const QFont& base, bool isFile)
{
    if (!isFile) {
        return base;
    }
    QFont bold = base;
    bold.setBold(true);
    return bold;
}

// Ширина самой длинной строки без переносов.
int naturalWidth(const QString& text, const QFontMetrics& metrics)
{
    int width = 0;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        width = qMax(width, metrics.horizontalAdvance(line));
    }
    return width;
}

// QTextLayout не копируется, поэтому раскладка строится на месте.
void layoutText(QTextLayout* layout, const QString& text, const QFont& font,
                int width)
{
    layout->setText(text);
    layout->setFont(font);

    QTextOption option;
    // Ломаем и по словам, и внутри длинных слов/ссылок.
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout->setTextOption(option);

    layout->beginLayout();
    qreal y = 0;
    for (;;) {
        QTextLine line = layout->createLine();
        if (!line.isValid()) {
            break;
        }
        line.setLineWidth(qMax(1, width));
        line.setPosition(QPointF(0, y));
        y += line.height();
    }
    layout->endLayout();
}

int wrappedHeight(const QString& text, const QFont& font, int width)
{
    QTextLayout layout;
    layoutText(&layout, text, font, width);

    int height = 0;
    for (int i = 0; i < layout.lineCount(); ++i) {
        height += qCeil(layout.lineAt(i).height());
    }
    return height;
}

void drawWrapped(QPainter* painter, const QString& text, const QFont& font,
                 int width, const QPoint& topLeft)
{
    QTextLayout layout;
    layoutText(&layout, text, font, width);
    layout.draw(painter, QPointF(topLeft));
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

namespace {

// Геометрия одного пузыря: считается одинаково для sizeHint и paint.
struct BubbleGeometry {
    QString meta;
    QString primary;
    QString secondary;
    QFont primary_font;
    QFont meta_font;
    int contentWidth = 0;
    int metaHeight = 0;
    int primaryHeight = 0;
    int secondaryHeight = 0;
    int bubbleWidth = 0;
    int bubbleHeight = 0;
    int itemHeight = 0;
};

int availableWidth(const QStyleOptionViewItem& option)
{
    // Ширину берём у viewport: ширина самого view включает рамку и полосу
    // прокрутки, из-за чего пузырь мог вылезти за край.
    if (const auto* view =
            qobject_cast<const QAbstractItemView*>(option.widget)) {
        return qMax(120, view->viewport()->width() - 2 * kMargin);
    }
    if (option.widget) {
        return qMax(120, option.widget->width() - 2 * kMargin);
    }
    return qMax(120, option.rect.width() - 2 * kMargin);
}

BubbleGeometry computeBubble(const QStyleOptionViewItem& option,
                             const ChatMessage& message, bool own,
                             const QString& peerName)
{
    BubbleGeometry geometry;

    geometry.primary_font = primaryFont(option.font, message.isFile);
    geometry.meta_font = option.font;
    geometry.meta_font.setPointSizeF(
        qMax(7.0, option.font.pointSizeF() - 1.5));

    const QFontMetrics primaryMetrics(geometry.primary_font);
    const QFontMetrics metaMetrics(geometry.meta_font);

    geometry.meta = own ? QStringLiteral("Вы") : peerName;
    geometry.meta += QStringLiteral(" · ") + timeText(message.sentAt);
    if (own) {
        if (message.read) {
            geometry.meta += QStringLiteral("  ✓✓");
        } else if (message.delivered) {
            geometry.meta += QStringLiteral("  ✓");
        } else {
            geometry.meta += QStringLiteral("  🕓");
        }
    }

    geometry.primary = message.isFile
        ? QStringLiteral("📎 ") + message.file.filename
        : message.body;
    geometry.secondary =
        message.isFile
            ? QStringLiteral("%1 · %2").arg(humanSize(message.file.size),
                                            fileStatus(message))
            : QString();

    const int available = availableWidth(option);
    // Пузырь не шире окна даже в очень узком чате.
    const int maxBubbleWidth =
        qMin(640, qMax(160, static_cast<int>(available * 0.80)));
    const int maxContentWidth = qMax(80, maxBubbleWidth - 2 * kPadding);

    const int metaWidth = metaMetrics.horizontalAdvance(geometry.meta);
    const int secondaryWidth = geometry.secondary.isEmpty()
        ? 0
        : metaMetrics.horizontalAdvance(geometry.secondary);
    const int natural = naturalWidth(geometry.primary, primaryMetrics);

    // Пузырь не может быть уже строки с именем и временем, иначе она
    // обрезается; и не шире допустимого максимума.
    // +4 px запаса: эмодзи и жирные глифы могут быть шире расчётной ширины.
    geometry.contentWidth = qMin(
        maxContentWidth,
        qMax(natural, qMax(metaWidth, secondaryWidth)) + 4);

    geometry.metaHeight = metaMetrics.height();
    geometry.primaryHeight = qMax(
        geometry.metaHeight,
        wrappedHeight(geometry.primary, geometry.primary_font,
                      geometry.contentWidth));
    geometry.secondaryHeight =
        geometry.secondary.isEmpty()
            ? 0
            : wrappedHeight(geometry.secondary, geometry.meta_font,
                            geometry.contentWidth)
                + 2;

    geometry.bubbleWidth = geometry.contentWidth + 2 * kPadding;
    geometry.bubbleHeight = kPadding + geometry.metaHeight + 2
        + geometry.primaryHeight + geometry.secondaryHeight + kPadding;
    geometry.itemHeight = kSpacing + geometry.bubbleHeight + kSpacing;
    return geometry;
}

} // namespace

QSize MessageDelegate::sizeHint(const QStyleOptionViewItem& option,
                                const QModelIndex& index) const
{
    const ChatMessage message = messageFromIndex(index);
    const bool own = message.fromUin == m_selfUin;
    const BubbleGeometry geometry =
        computeBubble(option, message, own, m_peerName);

    int width = option.rect.width();
    if (const auto* view =
            qobject_cast<const QAbstractItemView*>(option.widget)) {
        width = view->viewport()->width();
    } else if (width <= 0 && option.widget) {
        width = option.widget->width();
    }
    if (width <= 0) {
        width = geometry.bubbleWidth + 2 * kMargin;
    }
    return QSize(width, geometry.itemHeight);
}

void MessageDelegate::paint(QPainter* painter,
                            const QStyleOptionViewItem& option,
                            const QModelIndex& index) const
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::TextAntialiasing);

    const ChatMessage message = messageFromIndex(index);
    const bool own = message.fromUin == m_selfUin;
    const BubbleGeometry geometry =
        computeBubble(option, message, own, m_peerName);

    const int x = own ? option.rect.right() - kMargin - geometry.bubbleWidth
                      : option.rect.left() + kMargin;
    const int y = option.rect.top() + kSpacing;

    const QRect bubble(x, y, geometry.bubbleWidth, geometry.bubbleHeight);

    QColor background = own ? QColor(0xd8, 0xf0, 0xc8)
                            : QColor(0xff, 0xff, 0xff);
    QColor border = own ? QColor(0xb9, 0xdd, 0xa6)
                        : QColor(0xdc, 0xdf, 0xe3);
    if (message.isFile
        && message.file.status == QLatin1String("failed")) {
        background = QColor(0xfd, 0xe7, 0xe6);
        border = QColor(0xf0, 0xb8, 0xb4);
    }

    painter->setPen(QPen(border, 1));
    painter->setBrush(background);
    painter->drawRoundedRect(bubble, 8, 8);

    const int contentLeft = x + kPadding;
    const int contentTop = y + kPadding;
    const int contentWidth = bubble.width() - 2 * kPadding;

    // Строка метаданных: имя, время, галочки. Если не влезает — эллипсис.
    const QFontMetrics metaMetrics(geometry.meta_font);
    const QString meta = metaMetrics.elidedText(geometry.meta,
                                                Qt::ElideRight,
                                                contentWidth);
    painter->setFont(geometry.meta_font);
    painter->setPen(QColor(0x6b, 0x72, 0x80));
    painter->drawText(QRect(contentLeft, contentTop, contentWidth,
                            geometry.metaHeight),
                      Qt::AlignLeft | Qt::AlignVCenter, meta);

    painter->setFont(geometry.primary_font);
    painter->setPen(QColor(0x1d, 0x1f, 0x24));
    const int primaryTop = contentTop + geometry.metaHeight + 2;
    drawWrapped(painter, geometry.primary, geometry.primary_font,
                contentWidth, QPoint(contentLeft, primaryTop));

    if (!geometry.secondary.isEmpty()) {
        painter->setFont(geometry.meta_font);
        painter->setPen(QColor(0x5c, 0x63, 0x70));
        const int secondaryTop =
            primaryTop + geometry.primaryHeight + 2;
        drawWrapped(painter, geometry.secondary, geometry.meta_font,
                    contentWidth, QPoint(contentLeft, secondaryTop));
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
    setMinimumSize(360, 320);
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
    // Отступы между пузырями задаёт делегат; spacing списка добавил бы
    // горизонтальную прокрутку шириной ровно в эти отступы.
    m_view->setSpacing(0);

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
