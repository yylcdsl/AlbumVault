#include "core/devicesync/protocol.h"

#include "core/devicesync/pairingcrypto.h"

#include <QIODevice>
#include <QJsonDocument>
#include <QJsonParseError>

namespace album::sync {

namespace {

QString keyOf(const char *name)
{
    return QString::fromLatin1(name);
}

bool fail(QString *error, quint16 *errorCode, const QString &message, quint16 code)
{
    if (error)
        *error = message;
    if (errorCode)
        *errorCode = code;
    return false;
}

// 读满指定字节：QBuffer 直接失败，socket 则等待数据到达
bool readExact(QIODevice *device, char *data, qint64 size, QString *error, quint16 *errorCode)
{
    qint64 got = 0;
    while (got < size) {
        const qint64 n = device->read(data + got, size - got);
        if (n > 0) {
            got += n;
            continue;
        }
        if (n < 0)
            return fail(error, errorCode, device->errorString(), error_code::kIoError);
        if (device->isSequential()) {
            if (!device->waitForReadyRead(kReadTimeoutMs))
                return fail(error, errorCode, QStringLiteral("等待数据超时"), error_code::kTimeout);
        } else {
            return fail(error, errorCode, QStringLiteral("数据不足"), error_code::kIoError);
        }
    }
    return true;
}

void appendU32(QByteArray &out, quint32 value)
{
    out.append(static_cast<char>((value >> 24) & 0xFF));
    out.append(static_cast<char>((value >> 16) & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    out.append(static_cast<char>(value & 0xFF));
}

quint32 readU32(const QByteArray &data, int offset)
{
    return (quint32(quint8(data.at(offset))) << 24)
           | (quint32(quint8(data.at(offset + 1))) << 16)
           | (quint32(quint8(data.at(offset + 2))) << 8)
           | quint32(quint8(data.at(offset + 3)));
}

QByteArray toJson(const QJsonObject &obj)
{
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QJsonObject baseObject()
{
    return QJsonObject();
}

} // namespace

QByteArray FrameCodec::buildHeader(quint8 type, quint16 flags, quint32 seq, quint32 payloadLen)
{
    QByteArray header;
    header.reserve(kHeaderSize);
    header.append(kMagic, 4);
    header.append(static_cast<char>(kVersion));
    header.append(static_cast<char>(type));
    header.append(static_cast<char>((flags >> 8) & 0xFF));
    header.append(static_cast<char>(flags & 0xFF));
    appendU32(header, seq);
    appendU32(header, payloadLen);
    return header;
}

bool FrameCodec::write(QIODevice *device, quint8 type, quint32 seq, const QByteArray &payload,
                       const QByteArray *key, QString *error)
{
    if (!device)
        return fail(error, nullptr, QStringLiteral("device 为空"), error_code::kIoError);
    if (payload.size() > kMaxPayload)
        return fail(error, nullptr, QStringLiteral("payload 过大"), error_code::kIoError);

    const quint16 flags = key ? frame_flag::kHasTag : 0;
    const QByteArray header = buildHeader(type, flags, seq, quint32(payload.size()));

    QByteArray bytes = header;
    bytes.append(payload);
    if (key)
        bytes.append(PairingCrypto::hmacSha256(*key, header + payload));

    if (device->write(bytes) != bytes.size())
        return fail(error, nullptr, device->errorString(), error_code::kIoError);
    return true;
}

bool FrameCodec::read(QIODevice *device, const QByteArray *key, Frame *frame, QString *error,
                      quint16 *errorCode)
{
    if (!device || !frame)
        return fail(error, errorCode, QStringLiteral("参数为空"), error_code::kIoError);

    QByteArray header(kHeaderSize, '\0');
    if (!readExact(device, header.data(), kHeaderSize, error, errorCode))
        return false;

    if (!header.startsWith(QByteArray(kMagic, 4)))
        return fail(error, errorCode, QStringLiteral("magic 不匹配"), error_code::kBadMagic);

    const quint8 version = quint8(header.at(4));
    if (version != kVersion)
        return fail(error, errorCode, QStringLiteral("协议版本不支持"),
                    error_code::kBadVersion);

    const quint8 type = quint8(header.at(5));
    const quint16 flags = quint16((quint16(quint8(header.at(6))) << 8) | quint8(header.at(7)));
    const quint32 seq = readU32(header, 8);
    const quint32 length = readU32(header, 12);

    if (qint64(length) > kMaxPayload)
        return fail(error, errorCode, QStringLiteral("payload 长度非法"), error_code::kIoError);

    QByteArray payload(int(length), '\0');
    if (length > 0 && !readExact(device, payload.data(), length, error, errorCode))
        return false;

    if ((flags & frame_flag::kHasTag) != 0) {
        QByteArray tag(kTagSize, '\0');
        if (!readExact(device, tag.data(), kTagSize, error, errorCode))
            return false;
        if (!key)
            return fail(error, errorCode, QStringLiteral("未预期的 tag"), error_code::kAuthFailed);
        const QByteArray expect = PairingCrypto::hmacSha256(*key, header + payload);
        if (!PairingCrypto::constantTimeEquals(expect, tag))
            return fail(error, errorCode, QStringLiteral("tag 校验失败"),
                        error_code::kAuthFailed);
    } else if (key && type != msg::kError) {
        // ERROR 帧允许不带 tag：对端密钥不一致时也要能读到错误码
        return fail(error, errorCode, QStringLiteral("缺少 tag"), error_code::kAuthFailed);
    }

    frame->type = type;
    frame->flags = flags;
    frame->seq = seq;
    frame->payload = payload;
    return true;
}

FrameCodec::ParseResult FrameCodec::parseBuffer(QByteArray *buffer, const QByteArray *key,
                                                Frame *frame, QString *error,
                                                quint16 *errorCode)
{
    if (!buffer || !frame) {
        fail(error, errorCode, QStringLiteral("参数为空"), error_code::kIoError);
        return ParseResult::Error;
    }
    if (buffer->size() < kHeaderSize)
        return ParseResult::NeedMore;

    const char *p = buffer->constData();
    if (buffer->size() < 4 || QByteArray(p, 4) != QByteArray(kMagic, 4)) {
        fail(error, errorCode, QStringLiteral("magic 不匹配"), error_code::kBadMagic);
        return ParseResult::Error;
    }
    const quint8 version = quint8(p[4]);
    if (version != kVersion) {
        fail(error, errorCode, QStringLiteral("协议版本不支持"), error_code::kBadVersion);
        return ParseResult::Error;
    }

    const quint8 type = quint8(p[5]);
    const quint16 flags = quint16((quint16(quint8(p[6])) << 8) | quint8(p[7]));
    const quint32 seq = readU32(*buffer, 8);
    const quint32 length = readU32(*buffer, 12);
    if (qint64(length) > kMaxPayload) {
        fail(error, errorCode, QStringLiteral("payload 长度非法"), error_code::kIoError);
        return ParseResult::Error;
    }

    const bool hasTag = (flags & frame_flag::kHasTag) != 0;
    const qint64 need = kHeaderSize + qint64(length) + (hasTag ? kTagSize : 0);
    if (buffer->size() < need)
        return ParseResult::NeedMore;

    const QByteArray header = buffer->left(kHeaderSize);
    const QByteArray payload = buffer->mid(kHeaderSize, int(length));

    if (hasTag) {
        const QByteArray tag = buffer->mid(kHeaderSize + int(length), kTagSize);
        if (!key) {
            fail(error, errorCode, QStringLiteral("未预期的 tag"), error_code::kAuthFailed);
            return ParseResult::Error;
        }
        const QByteArray expect = PairingCrypto::hmacSha256(*key, header + payload);
        if (!PairingCrypto::constantTimeEquals(expect, tag)) {
            fail(error, errorCode, QStringLiteral("tag 校验失败"), error_code::kAuthFailed);
            return ParseResult::Error;
        }
    } else if (key && type != msg::kError) {
        fail(error, errorCode, QStringLiteral("缺少 tag"), error_code::kAuthFailed);
        return ParseResult::Error;
    }

    frame->type = type;
    frame->flags = flags;
    frame->seq = seq;
    frame->payload = payload;
    buffer->remove(0, int(need));
    return ParseResult::Ok;
}

// ---------------------------------------------------------------------------
// 控制消息
// ---------------------------------------------------------------------------
namespace messages {

QByteArray hello(const QString &devId, const QString &name, const QString &nonce)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kDevId), devId);
    obj.insert(keyOf(json_key::kName), name);
    obj.insert(keyOf(json_key::kProtoVer), int(kVersion));
    obj.insert(keyOf(json_key::kNonce), nonce);
    return toJson(obj);
}

QByteArray helloAck(const QString &devId, const QString &name, const QString &nonce,
                    bool needPair)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kDevId), devId);
    obj.insert(keyOf(json_key::kName), name);
    obj.insert(keyOf(json_key::kProtoVer), int(kVersion));
    obj.insert(keyOf(json_key::kNonce), nonce);
    obj.insert(keyOf(json_key::kNeedPair), needPair);
    return toJson(obj);
}

QByteArray pairReq(const QString &devId, const QString &proofHex)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kDevId), devId);
    obj.insert(keyOf(json_key::kProof), proofHex);
    return toJson(obj);
}

QByteArray pairOk(const QString &devId, const QString &proofHex)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kDevId), devId);
    obj.insert(keyOf(json_key::kProof), proofHex);
    return toJson(obj);
}

QByteArray auth(const QString &devId, const QString &proofHex)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kDevId), devId);
    obj.insert(keyOf(json_key::kProof), proofHex);
    return toJson(obj);
}

QByteArray authOk(bool ok, quint16 errorCode)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kOk), ok);
    obj.insert(keyOf(json_key::kErrorCode), int(errorCode));
    return toJson(obj);
}

QByteArray offer(const QString &tid, const QString &originName, int type, qint64 size,
                 const QString &sha256, qint64 mtime, const QString &srcDev,
                 const QString &mode, int remaining)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kTid), tid);
    obj.insert(keyOf(json_key::kOriginName), originName);
    obj.insert(keyOf(json_key::kType), type);
    obj.insert(keyOf(json_key::kSize), double(size));
    obj.insert(keyOf(json_key::kSha256), sha256);
    obj.insert(keyOf(json_key::kMtime), double(mtime));
    obj.insert(keyOf(json_key::kSrcDev), srcDev);
    // 漫画包导入方式。老版本手机不认识这个键，只会退化成整体替换
    // "merge"=只补选中章节；"replace"=整部覆盖手机上同名漫画
    if (!mode.isEmpty())
        obj.insert(keyOf(json_key::kMode), mode);
    // 批量发送：本文件之后还排队的文件数。手机端据此把"接收"当成"全部接收"，
    // 只确认一次就开始连续接收；>=2 时手机进度窗还会显示"第 N / M 个"
    if (remaining > 0)
        obj.insert(QStringLiteral("remain"), remaining);
    return toJson(obj);
}

QByteArray accept(const QString &tid, bool accepted, const QString &reason)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kTid), tid);
    obj.insert(keyOf(json_key::kAccepted), accepted);
    obj.insert(keyOf(json_key::kReason), reason);
    return toJson(obj);
}

QByteArray dataAck(qint64 received)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kReceived), double(received));
    return toJson(obj);
}

QByteArray done(const QString &tid, const QString &sha256, qint64 size)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kTid), tid);
    obj.insert(keyOf(json_key::kSha256), sha256);
    obj.insert(keyOf(json_key::kSize), double(size));
    return toJson(obj);
}

QByteArray result(const QString &tid, bool ok, quint16 errorCode, const QString &message)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kTid), tid);
    obj.insert(keyOf(json_key::kOk), ok);
    obj.insert(keyOf(json_key::kErrorCode), int(errorCode));
    obj.insert(keyOf(json_key::kMessage), message);
    return toJson(obj);
}

QByteArray cancel(const QString &tid, const QString &reason)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kTid), tid);
    obj.insert(keyOf(json_key::kReason), reason);
    return toJson(obj);
}

QByteArray error(quint16 errorCode, const QString &message)
{
    QJsonObject obj = baseObject();
    obj.insert(keyOf(json_key::kErrorCode), int(errorCode));
    obj.insert(keyOf(json_key::kMessage), message);
    return toJson(obj);
}

QJsonObject parse(const QByteArray &payload, bool *ok)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
    const bool good = (err.error == QJsonParseError::NoError) && doc.isObject();
    if (ok)
        *ok = good;
    return good ? doc.object() : QJsonObject();
}

} // namespace messages

} // namespace album::sync
