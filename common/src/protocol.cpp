#include "icq/protocol.h"

#include "icq/limits.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QtEndian>

namespace icq {

namespace {

constexpr qsizetype kHeaderSize = 4;
constexpr double kMaxExactJsonInteger = 9007199254740991.0; // 2^53 - 1

QJsonValue idToJson(quint64 id)
{
    // QJsonValue хранит числа как double; для курсовых id хватает 2^53.
    return QJsonValue(static_cast<double>(id));
}

FrameResult makeError(const QString& message)
{
    FrameResult result;
    result.status = FrameResult::Status::Error;
    result.error = message;
    return result;
}

} // namespace

void ProtocolCodec::append(const QByteArray& data)
{
    if (!data.isEmpty()) {
        m_buffer.append(data);
    }
}

void ProtocolCodec::clear()
{
    m_buffer.clear();
}

qsizetype ProtocolCodec::bufferedBytes() const
{
    return m_buffer.size();
}

FrameResult ProtocolCodec::nextFrame()
{
    if (m_buffer.size() < kHeaderSize) {
        return {};
    }

    const quint32 length =
        qFromBigEndian<quint32>(m_buffer.constData());

    if (length == 0 || length > limits::kMaxFrameSize) {
        m_buffer.clear();
        return makeError(
            QStringLiteral("invalid frame length: %1").arg(length));
    }

    const qsizetype total = kHeaderSize + static_cast<qsizetype>(length);
    if (m_buffer.size() < total) {
        return {};
    }

    const QByteArray payload = m_buffer.mid(kHeaderSize, length);
    m_buffer.remove(0, total);

    QString error;
    const auto frame = decode(payload, &error);
    if (!frame) {
        return makeError(error);
    }

    FrameResult result;
    result.status = FrameResult::Status::FrameReady;
    result.frame = *frame;
    return result;
}

std::optional<QByteArray> ProtocolCodec::encode(const QJsonObject& frame,
                                                QString* error)
{
    const QJsonDocument document(frame);
    const QByteArray json = document.toJson(QJsonDocument::Compact);

    if (json.size() > static_cast<qsizetype>(limits::kMaxFrameSize)) {
        if (error) {
            *error = QStringLiteral("frame is too large: %1 bytes")
                         .arg(json.size());
        }
        return std::nullopt;
    }

    QByteArray out(kHeaderSize, '\0');
    qToBigEndian<quint32>(static_cast<quint32>(json.size()), out.data());
    out.append(json);
    return out;
}

std::optional<QJsonObject> ProtocolCodec::decode(const QByteArray& payload,
                                                  QString* error)
{
    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(payload, &parseError);

    if (parseError.error != QJsonParseError::NoError) {
        if (error) {
            *error = QStringLiteral("invalid JSON at offset %1: %2")
                         .arg(parseError.offset)
                         .arg(parseError.errorString());
        }
        return std::nullopt;
    }

    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("frame payload must be a JSON object");
        }
        return std::nullopt;
    }

    return document.object();
}

QJsonObject makeRequest(quint64 id, const QString& method,
                        const QJsonObject& payload)
{
    QJsonObject frame;
    frame.insert(QStringLiteral("v"), limits::kProtocolVersion);
    frame.insert(QStringLiteral("type"), QStringLiteral("request"));
    frame.insert(QStringLiteral("id"), idToJson(id));
    frame.insert(QStringLiteral("method"), method);
    frame.insert(QStringLiteral("payload"), payload);
    return frame;
}

QJsonObject makeResponse(quint64 id, const QJsonObject& payload)
{
    QJsonObject frame;
    frame.insert(QStringLiteral("v"), limits::kProtocolVersion);
    frame.insert(QStringLiteral("type"), QStringLiteral("response"));
    frame.insert(QStringLiteral("id"), idToJson(id));
    frame.insert(QStringLiteral("ok"), true);
    frame.insert(QStringLiteral("payload"), payload);
    return frame;
}

QJsonObject makeErrorResponse(quint64 id, ErrorCode code,
                              const QString& message,
                              const QJsonObject& details)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), errorCodeToString(code));
    error.insert(QStringLiteral("message"), message);
    if (!details.isEmpty()) {
        error.insert(QStringLiteral("details"), details);
    }

    QJsonObject frame;
    frame.insert(QStringLiteral("v"), limits::kProtocolVersion);
    frame.insert(QStringLiteral("type"), QStringLiteral("response"));
    frame.insert(QStringLiteral("id"), idToJson(id));
    frame.insert(QStringLiteral("ok"), false);
    frame.insert(QStringLiteral("error"), error);
    return frame;
}

QJsonObject makeEvent(const QString& event, const QJsonObject& payload)
{
    QJsonObject frame;
    frame.insert(QStringLiteral("v"), limits::kProtocolVersion);
    frame.insert(QStringLiteral("type"), QStringLiteral("event"));
    frame.insert(QStringLiteral("event"), event);
    frame.insert(QStringLiteral("payload"), payload);
    return frame;
}

std::optional<EnvelopeType> envelopeType(const QJsonObject& frame)
{
    const QString type = frame.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("request")) {
        return EnvelopeType::Request;
    }
    if (type == QLatin1String("response")) {
        return EnvelopeType::Response;
    }
    if (type == QLatin1String("event")) {
        return EnvelopeType::Event;
    }
    return std::nullopt;
}

bool isRequest(const QJsonObject& frame)
{
    return envelopeType(frame) == EnvelopeType::Request;
}

bool isResponse(const QJsonObject& frame)
{
    return envelopeType(frame) == EnvelopeType::Response;
}

bool isEvent(const QJsonObject& frame)
{
    return envelopeType(frame) == EnvelopeType::Event;
}

std::optional<quint64> envelopeId(const QJsonObject& frame)
{
    const QJsonValue value = frame.value(QStringLiteral("id"));
    if (!value.isDouble()) {
        return std::nullopt;
    }

    const double number = value.toDouble();
    if (number < 0.0 || number > kMaxExactJsonInteger) {
        return std::nullopt;
    }

    return static_cast<quint64>(number);
}

QString envelopeMethod(const QJsonObject& frame)
{
    return frame.value(QStringLiteral("method")).toString();
}

QString envelopeEvent(const QJsonObject& frame)
{
    return frame.value(QStringLiteral("event")).toString();
}

QJsonObject envelopePayload(const QJsonObject& frame)
{
    return frame.value(QStringLiteral("payload")).toObject();
}

} // namespace icq
