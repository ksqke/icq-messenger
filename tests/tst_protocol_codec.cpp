#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include "icq/limits.h"
#include "icq/protocol.h"

using icq::EnvelopeType;
using icq::ErrorCode;
using icq::FrameResult;
using icq::ProtocolCodec;

namespace {

QByteArray jsonBytes(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray frameWithPayload(const QByteArray& payload)
{
    QByteArray out(4, '\0');
    qToBigEndian<quint32>(static_cast<quint32>(payload.size()), out.data());
    out.append(payload);
    return out;
}

int statusValue(FrameResult::Status status)
{
    return static_cast<int>(status);
}

} // namespace

class ProtocolCodecTest : public QObject
{
    Q_OBJECT

private slots:
    void roundTrip();
    void partialHeader();
    void partialBody();
    void splitByteByByte();
    void twoFramesInOneBuffer();
    void rejectsZeroLength();
    void rejectsOversizedFrame();
    void rejectsInvalidJson();
    void rejectsNonObjectJson();
    void rejectsOversizedEncode();
    void envelopeHelpers();
    void errorCodeRoundTrip();
};

void ProtocolCodecTest::roundTrip()
{
    const QJsonObject payload{{QStringLiteral("uin"), 123456}};
    const QJsonObject frame =
        icq::makeRequest(42, QStringLiteral("auth.login"), payload);

    const auto encoded = ProtocolCodec::encode(frame);
    QVERIFY(encoded.has_value());

    ProtocolCodec codec;
    codec.append(*encoded);

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::FrameReady));
    QCOMPARE(jsonBytes(result.frame), jsonBytes(frame));
    QCOMPARE(codec.bufferedBytes(), qsizetype(0));
}

void ProtocolCodecTest::partialHeader()
{
    const QJsonObject frame =
        icq::makeRequest(1, QStringLiteral("system.ping"));
    const auto encoded = ProtocolCodec::encode(frame);
    QVERIFY(encoded.has_value());

    ProtocolCodec codec;
    codec.append(encoded->left(2));

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::NeedMoreData));
    QCOMPARE(codec.bufferedBytes(), qsizetype(2));
}

void ProtocolCodecTest::partialBody()
{
    const QJsonObject frame =
        icq::makeRequest(2, QStringLiteral("system.ping"));
    const auto encoded = ProtocolCodec::encode(frame);
    QVERIFY(encoded.has_value());

    ProtocolCodec codec;
    codec.append(encoded->left(encoded->size() - 1));

    FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::NeedMoreData));

    codec.append(encoded->right(1));
    result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::FrameReady));
    QCOMPARE(jsonBytes(result.frame), jsonBytes(frame));
}

void ProtocolCodecTest::splitByteByByte()
{
    const QJsonObject frame =
        icq::makeRequest(3, QStringLiteral("system.ping"));
    const auto encoded = ProtocolCodec::encode(frame);
    QVERIFY(encoded.has_value());

    ProtocolCodec codec;
    for (qsizetype i = 0; i < encoded->size(); ++i) {
        codec.append(encoded->mid(i, 1));
        const FrameResult result = codec.nextFrame();

        if (i + 1 < encoded->size()) {
            QCOMPARE(statusValue(result.status),
                     statusValue(FrameResult::Status::NeedMoreData));
        } else {
            QCOMPARE(statusValue(result.status),
                     statusValue(FrameResult::Status::FrameReady));
            QCOMPARE(jsonBytes(result.frame), jsonBytes(frame));
        }
    }
}

void ProtocolCodecTest::twoFramesInOneBuffer()
{
    const QJsonObject first =
        icq::makeRequest(4, QStringLiteral("system.ping"));
    const QJsonObject second =
        icq::makeRequest(5, QStringLiteral("system.ping"));

    const auto encodedFirst = ProtocolCodec::encode(first);
    const auto encodedSecond = ProtocolCodec::encode(second);
    QVERIFY(encodedFirst.has_value());
    QVERIFY(encodedSecond.has_value());

    ProtocolCodec codec;
    codec.append(*encodedFirst);
    codec.append(*encodedSecond);

    FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::FrameReady));
    QCOMPARE(jsonBytes(result.frame), jsonBytes(first));

    result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::FrameReady));
    QCOMPARE(jsonBytes(result.frame), jsonBytes(second));

    result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::NeedMoreData));
}

void ProtocolCodecTest::rejectsZeroLength()
{
    ProtocolCodec codec;
    codec.append(QByteArray(4, '\0'));

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::Error));
    QVERIFY(!result.error.isEmpty());
    QCOMPARE(codec.bufferedBytes(), qsizetype(0));
}

void ProtocolCodecTest::rejectsOversizedFrame()
{
    QByteArray header(4, '\0');
    qToBigEndian<quint32>(icq::limits::kMaxFrameSize + 1, header.data());

    ProtocolCodec codec;
    codec.append(header);

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::Error));
    QVERIFY(!result.error.isEmpty());
    QCOMPARE(codec.bufferedBytes(), qsizetype(0));
}

void ProtocolCodecTest::rejectsInvalidJson()
{
    ProtocolCodec codec;
    codec.append(frameWithPayload(QByteArrayLiteral("{")));

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::Error));
    QVERIFY(!result.error.isEmpty());
}

void ProtocolCodecTest::rejectsNonObjectJson()
{
    ProtocolCodec codec;
    codec.append(frameWithPayload(QByteArrayLiteral("[1,2]")));

    const FrameResult result = codec.nextFrame();
    QCOMPARE(statusValue(result.status),
             statusValue(FrameResult::Status::Error));
    QVERIFY(!result.error.isEmpty());
}

void ProtocolCodecTest::rejectsOversizedEncode()
{
    QJsonObject frame;
    frame.insert(QStringLiteral("body"),
                 QString(icq::limits::kMaxFrameSize, QLatin1Char('x')));

    QString error;
    const auto encoded = ProtocolCodec::encode(frame, &error);
    QVERIFY(!encoded.has_value());
    QVERIFY(!error.isEmpty());
}

void ProtocolCodecTest::envelopeHelpers()
{
    QJsonObject payload;
    payload.insert(QStringLiteral("uin"), 123456);

    const QJsonObject request =
        icq::makeRequest(7, QStringLiteral("auth.login"), payload);
    QCOMPARE(request.value(QStringLiteral("v")).toInt(),
             icq::limits::kProtocolVersion);
    QCOMPARE(request.value(QStringLiteral("type")).toString(),
             QStringLiteral("request"));
    QVERIFY(icq::isRequest(request));
    QVERIFY(!icq::isResponse(request));
    QVERIFY(!icq::isEvent(request));

    const auto id = icq::envelopeId(request);
    QVERIFY(id.has_value());
    QCOMPARE(*id, quint64(7));
    QCOMPARE(icq::envelopeMethod(request), QStringLiteral("auth.login"));
    QCOMPARE(icq::envelopePayload(request).value(QStringLiteral("uin")).toInt(),
             123456);

    const QJsonObject response =
        icq::makeResponse(7, QJsonObject{{QStringLiteral("server_id"), 1001}});
    QVERIFY(icq::isResponse(response));
    QCOMPARE(response.value(QStringLiteral("ok")).toBool(), true);

    const QJsonObject error = icq::makeErrorResponse(
        8, ErrorCode::AuthFailed, QStringLiteral("bad credentials"));
    QVERIFY(icq::isResponse(error));
    QCOMPARE(error.value(QStringLiteral("ok")).toBool(), false);
    QCOMPARE(error.value(QStringLiteral("error"))
                 .toObject()
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("AUTH_FAILED"));

    const QJsonObject event =
        icq::makeEvent(QStringLiteral("presence.update"),
                       QJsonObject{{QStringLiteral("uin"), 1}});
    QVERIFY(icq::isEvent(event));
    QCOMPARE(icq::envelopeEvent(event), QStringLiteral("presence.update"));
    const auto type = icq::envelopeType(event);
    QVERIFY(type.has_value());
    QCOMPARE(static_cast<int>(*type), static_cast<int>(EnvelopeType::Event));
}

void ProtocolCodecTest::errorCodeRoundTrip()
{
    const ErrorCode codes[] = {
        ErrorCode::BadRequest,
        ErrorCode::AuthFailed,
        ErrorCode::Blocked,
        ErrorCode::ChecksumMismatch,
        ErrorCode::Internal,
    };

    for (const ErrorCode code : codes) {
        const QString text = icq::errorCodeToString(code);
        QVERIFY(!text.isEmpty());

        const auto parsed = icq::errorCodeFromString(text);
        QVERIFY(parsed.has_value());
        QCOMPARE(static_cast<int>(*parsed), static_cast<int>(code));
    }

    QVERIFY(!icq::errorCodeFromString(QStringLiteral("NOPE")).has_value());
}

QTEST_MAIN(ProtocolCodecTest)

#include "tst_protocol_codec.moc"
