#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

#include "icq/errors.h"

namespace icq {

enum class EnvelopeType {
    Request,
    Response,
    Event,
};

struct FrameResult {
    enum class Status {
        NeedMoreData,
        FrameReady,
        Error,
    };

    Status status = Status::NeedMoreData;
    QJsonObject frame;
    QString error;
};

class ProtocolCodec {
public:
    ProtocolCodec() = default;

    void append(const QByteArray& data);
    void clear();

    qsizetype bufferedBytes() const;

    // Извлекает один кадр из буфера. При ошибке буфер очищается.
    FrameResult nextFrame();

    static std::optional<QByteArray> encode(const QJsonObject& frame,
                                            QString* error = nullptr);
    static std::optional<QJsonObject> decode(const QByteArray& payload,
                                             QString* error = nullptr);

private:
    QByteArray m_buffer;
};

QJsonObject makeRequest(quint64 id, const QString& method,
                        const QJsonObject& payload = {});
QJsonObject makeResponse(quint64 id, const QJsonObject& payload = {});
QJsonObject makeErrorResponse(quint64 id, ErrorCode code, const QString& message,
                              const QJsonObject& details = {});
QJsonObject makeEvent(const QString& event, const QJsonObject& payload = {});

std::optional<EnvelopeType> envelopeType(const QJsonObject& frame);
bool isRequest(const QJsonObject& frame);
bool isResponse(const QJsonObject& frame);
bool isEvent(const QJsonObject& frame);

std::optional<quint64> envelopeId(const QJsonObject& frame);
QString envelopeMethod(const QJsonObject& frame);
QString envelopeEvent(const QJsonObject& frame);
QJsonObject envelopePayload(const QJsonObject& frame);

} // namespace icq
