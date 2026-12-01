#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QtGlobal>

class QIODevice;

// 跨端同步协议常量（P0 契约）。
//
// 与 Android 端 sync/src/main/java/com/example/sync/protocol/SyncProtocol.kt
// 必须逐字段、逐数值一致；修改这里必须同步修改 Android 端与协议文档。
namespace album::sync {

// ---- 帧 ----
constexpr char kMagic[4] = { 'A', 'L', 'B', 'S' };
constexpr quint8 kVersion = 1;
// magic(4) + ver(1) + type(1) + flags(2) + seq(4) + len(4)
constexpr int kHeaderSize = 16;
constexpr int kTagSize = 32;

// ---- 文件类型（与 Android SyncProtocol 一致）----
constexpr int kTypeImage = 1;
constexpr int kTypeVideo = 2;
constexpr int kTypeDoc = 3;
// 漫画同步包：一个 zip，相对漫画根目录；Android 收到后整体覆盖 comic/
constexpr int kTypeComicPackage = 4;

// ---- 网络 ----
constexpr quint16 kTcpPort = 51234;
constexpr quint16 kUdpPort = 51235;
constexpr char kDiscoveryService[] = "album-sync";
constexpr int kDiscoveryIntervalMs = 2000;

// ---- 传输 ----
constexpr qint64 kChunkSize = 4LL * 1024 * 1024;              // 4 MB
constexpr qint64 kMaxFileSize = 10LL * 1024 * 1024 * 1024;    // 10 GB
constexpr int kMaxInflightChunks = 4;

// ---- 超时（毫秒） ----
constexpr int kConnectTimeoutMs = 5000;
constexpr int kHandshakeTimeoutMs = 10000;
constexpr int kOfferTimeoutMs = 30000;
constexpr int kReadTimeoutMs = 60000;
constexpr int kHeartbeatIntervalMs = 20000;
// 等待 RESULT 的超时：手机端要把整包解压成上万个文件再整体替换 comic/ 目录，
// 大漫画动辄几分钟，不能沿用数据 ACK 的 60 秒。接收方在落盘期间会发 DATA_ACK 心跳续命。
constexpr int kResultTimeoutMs = 10 * 60 * 1000;

// ---- 密钥 ----
constexpr int kPbkdf2Iterations = 10000;
constexpr int kKeySize = 32;
constexpr int kNonceSize = 16;

// 帧类型
namespace msg {
constexpr quint8 kHello = 0x01;
constexpr quint8 kHelloAck = 0x02;
constexpr quint8 kPairReq = 0x03;
constexpr quint8 kPairOk = 0x04;
constexpr quint8 kAuth = 0x05;
constexpr quint8 kAuthOk = 0x06;

constexpr quint8 kOffer = 0x10;
constexpr quint8 kAccept = 0x11;
constexpr quint8 kData = 0x12;
constexpr quint8 kDataAck = 0x13;
constexpr quint8 kDone = 0x14;
constexpr quint8 kResult = 0x15;
constexpr quint8 kCancel = 0x16;
constexpr quint8 kError = 0x17;
// 保活帧：两端都忽略内容，只为别让对方"长时间收不到帧"。
// 手机端 socket 有 READ_TIMEOUT_MS(60s) 读超时，PC 空闲（例如等手机解压漫画）时
// 必须定期补一帧，否则手机会自己把连接断掉，PC 侧就只能报"手机连接已断开"。
constexpr quint8 kHeartbeat = 0x18;
} // namespace msg

// 帧头 flags 位
namespace frame_flag {
constexpr quint16 kHasTag = 0x0001;   // bit0=1：帧尾带 32B HMAC tag
} // namespace frame_flag

// JSON 字段名，两端统一小写下划线
namespace json_key {
constexpr char kDevId[] = "dev_id";
constexpr char kName[] = "name";
constexpr char kProtoVer[] = "proto_ver";
constexpr char kNonce[] = "nonce";
constexpr char kNeedPair[] = "need_pair";
constexpr char kProof[] = "proof";
constexpr char kOk[] = "ok";
constexpr char kErrorCode[] = "error_code";
constexpr char kMessage[] = "message";
constexpr char kTid[] = "tid";
constexpr char kOriginName[] = "origin_name";
constexpr char kType[] = "type";
constexpr char kSize[] = "size";
constexpr char kSha256[] = "sha256";
constexpr char kMtime[] = "mtime";
constexpr char kSrcDev[] = "src_dev";
// P0-10：漫画包导入方式。缺省/空=整体替换；"merge"=只补新增章节，不动手机上的其他章节
constexpr char kMode[] = "mode";
constexpr char kAccepted[] = "accepted";
constexpr char kReason[] = "reason";
constexpr char kReceived[] = "received";
constexpr char kSvc[] = "svc";
constexpr char kPort[] = "port";
} // namespace json_key

// 协议错误码
namespace error_code {
constexpr quint16 kOk = 0;
constexpr quint16 kBadMagic = 1;
constexpr quint16 kBadVersion = 2;
constexpr quint16 kNotPaired = 3;
constexpr quint16 kAuthFailed = 4;
constexpr quint16 kPairCodeExpired = 5;
constexpr quint16 kBusy = 6;
constexpr quint16 kLocked = 7;
constexpr quint16 kRejected = 8;
constexpr quint16 kIoError = 9;
constexpr quint16 kChecksumMismatch = 10;
constexpr quint16 kUnsupportedType = 11;
constexpr quint16 kFileTooLarge = 12;
constexpr quint16 kTimeout = 13;
} // namespace error_code

// ---------------------------------------------------------------------------
// 帧与消息
// ---------------------------------------------------------------------------

struct Frame {
    quint8 type = 0;
    quint16 flags = 0;
    quint32 seq = 0;
    QByteArray payload;

    bool hasTag() const { return (flags & frame_flag::kHasTag) != 0; }
};

constexpr qint64 kMaxPayload = kChunkSize + 64 * 1024;

class FrameCodec {
public:
    enum class ParseResult { NeedMore, Ok, Error };

    // 16B 帧头：magic(4) + ver(1) + type(1) + flags(2) + seq(4) + len(4)，大端
    static QByteArray buildHeader(quint8 type, quint16 flags, quint32 seq, quint32 payloadLen);

    // key 为空表示无 tag 帧（仅 HELLO / HELLO_ACK）
    static bool write(QIODevice *device, quint8 type, quint32 seq, const QByteArray &payload,
                      const QByteArray *key, QString *error = nullptr);

    static bool read(QIODevice *device, const QByteArray *key, Frame *frame,
                     QString *error = nullptr, quint16 *errorCode = nullptr);

    // 从缓冲区解出一帧（非阻塞，供 QTcpSocket 增量解析）；成功时已消费对应字节
    static ParseResult parseBuffer(QByteArray *buffer, const QByteArray *key, Frame *frame,
                                   QString *error = nullptr, quint16 *errorCode = nullptr);
};

// 控制消息的 JSON 编解码，字段名见 json_key
namespace messages {
QByteArray hello(const QString &devId, const QString &name, const QString &nonce);
QByteArray helloAck(const QString &devId, const QString &name, const QString &nonce, bool needPair);
QByteArray pairReq(const QString &devId, const QString &proofHex);
QByteArray pairOk(const QString &devId, const QString &proofHex);
QByteArray auth(const QString &devId, const QString &proofHex);
QByteArray authOk(bool ok, quint16 errorCode);
QByteArray offer(const QString &tid, const QString &originName, int type, qint64 size,
                 const QString &sha256, qint64 mtime, const QString &srcDev,
                 const QString &mode = QString(), int remaining = 0);
QByteArray accept(const QString &tid, bool accepted, const QString &reason);
QByteArray dataAck(qint64 received);
QByteArray done(const QString &tid, const QString &sha256, qint64 size);
QByteArray result(const QString &tid, bool ok, quint16 errorCode, const QString &message);
QByteArray cancel(const QString &tid, const QString &reason);
QByteArray error(quint16 errorCode, const QString &message);

QJsonObject parse(const QByteArray &payload, bool *ok = nullptr);
} // namespace messages

} // namespace album::sync
