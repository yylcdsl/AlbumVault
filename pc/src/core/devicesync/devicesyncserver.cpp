#include "core/devicesync/devicesyncserver.h"

#include "core/devicesync/pairingcrypto.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <utility>

namespace album::sync {

namespace {
constexpr int kMaxSessions = 4;
constexpr int kMaxTidLength = 128;

QString keyOf(const char *name)
{
    return QString::fromLatin1(name);
}

// sha256 必须是 64 位小写 hex
bool isSha256Hex(const QString &text)
{
    if (text.size() != 64)
        return false;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        if (!((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f')))
            return false;
    }
    return true;
}
} // namespace

DeviceSyncServer::DeviceSyncServer(const QString &dataRoot, QObject *parent)
    : QObject(parent)
    , m_store(QDir(dataRoot).filePath(QStringLiteral("sync_peers.json")))
    , m_dataRoot(dataRoot)
    , m_peersFilePath(QDir(dataRoot).filePath(QStringLiteral("sync_peers.json")))
{
    m_store.load();
    m_pairingCode = newPairingCode();
    m_autoAccept = QSettings().value(QStringLiteral("sync/autoAccept"), false).toBool();
}

DeviceSyncServer::~DeviceSyncServer()
{
    stop();
}

bool DeviceSyncServer::start(quint16 port)
{
    if (m_server && m_server->isListening())
        return true;

    m_store.load();
    if (m_server) {
        m_server->deleteLater();
        m_server = nullptr;
    }

    // P0-9：上次进程异常退出可能留下未完成的 .part，启动时统一清掉
    const QString incomingDir = QDir(inboxDir()).filePath(QStringLiteral(".incoming"));
    QDir staging(incomingDir);
    if (staging.exists()) {
        const QFileInfoList stale =
            staging.entryInfoList({ QStringLiteral("*.part") }, QDir::Files);
        for (const QFileInfo &info : stale)
            QFile::remove(info.absoluteFilePath());
        if (!stale.isEmpty())
            emit logMessage(QStringLiteral("已清理 %1 个上次残留的临时文件").arg(stale.size()));
    }

    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, &DeviceSyncServer::onNewConnection);
    if (!m_server->listen(QHostAddress::AnyIPv4, port)) {
        emit logMessage(QStringLiteral("同步端口监听失败: %1").arg(m_server->errorString()));
        m_server->deleteLater();
        m_server = nullptr;
        return false;
    }

    m_port = m_server->serverPort();

    // 保活巡检：手机端 socket 设了 60 秒读超时，只要 60 秒收不到帧就自行断开。
    // PC 空闲时（例如等手机解压上万张图）不会有任何出站帧，因此这里每 5 秒巡检一次，
    // 给空闲超过 15 秒的已鉴权会话补一帧 HEARTBEAT（对端忽略内容，只为续命）。
    if (!m_beatTimer) {
        m_beatTimer = new QTimer(this);
        m_beatTimer->setInterval(5000);
        connect(m_beatTimer, &QTimer::timeout, this, [this]() {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            for (Session *session : std::as_const(m_sessions)) {
                if (!session->authenticated || session->closing || !session->socket)
                    continue;
                if (now - session->lastBeatMs < 15000)
                    continue;
                send(session, msg::kHeartbeat, QByteArray(), true);
            }
        });
    }
    m_beatTimer->start();

    emit logMessage(QStringLiteral("同步服务已监听 %1，配对码 %2").arg(m_port).arg(m_pairingCode));
    return true;
}

void DeviceSyncServer::stop()
{
    if (m_beatTimer) {
        m_beatTimer->stop();
    }
    const QList<Session *> sessions = m_sessions.values();
    for (Session *session : sessions)
        closeSession(session);
    m_sessions.clear();

    // 已退役的会话在这里兜底释放；已排队的 singleShot 会发现列表里没有了而跳过
    for (Session *session : std::as_const(m_retired))
        delete session;
    m_retired.clear();

    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
}

bool DeviceSyncServer::isListening() const
{
    return m_server && m_server->isListening();
}

quint16 DeviceSyncServer::port() const
{
    return m_port;
}

QStringList DeviceSyncServer::pairedPeerNames() const
{
    QStringList names;
    for (const Peer &peer : m_store.peers())
        names.append(peer.name.isEmpty() ? peer.devId : peer.name);
    return names;
}

QString DeviceSyncServer::inboxDir() const
{
    return QDir(m_dataRoot).filePath(QStringLiteral("inbox"));
}

void DeviceSyncServer::setPairingCodeForTest(const QString &code)
{
    m_pairingCode = code;
    emit pairingCodeChanged();
}

QString DeviceSyncServer::newPairingCode() const
{
    const quint32 value = QRandomGenerator::system()->bounded(quint32(1000000));
    return QString::number(value).rightJustified(6, QLatin1Char('0'));
}

void DeviceSyncServer::onNewConnection()
{
    while (m_server->hasPendingConnections()) {
        QTcpSocket *socket = m_server->nextPendingConnection();

        if (m_sessions.size() >= kMaxSessions) {
            emit logMessage(QStringLiteral("连接数已满，拒绝 %1").arg(socket->peerAddress().toString()));
            socket->disconnectFromHost();
            socket->deleteLater();
            continue;
        }

        auto *session = new Session;
        session->socket = socket;
        session->remote = QStringLiteral("%1:%2")
                              .arg(socket->peerAddress().toString())
                              .arg(socket->peerPort());
        session->lastBeatMs = QDateTime::currentMSecsSinceEpoch();

        session->timer = new QTimer(this);
        session->timer->setSingleShot(true);
        connect(session->timer, &QTimer::timeout, this, &DeviceSyncServer::onHandshakeTimeout);
        session->timer->start(kHandshakeTimeoutMs);

        session->sendTimer = new QTimer(this);
        session->sendTimer->setSingleShot(true);
        connect(session->sendTimer, &QTimer::timeout, this, &DeviceSyncServer::onSendTimeout);

        // 接收确认超时：手机发来 OFFER 后 30 秒没人点“接收”就自动拒绝
        session->offerTimer = new QTimer(this);
        session->offerTimer->setSingleShot(true);
        connect(session->offerTimer, &QTimer::timeout, this, &DeviceSyncServer::onOfferTimeout);

        // 接收空闲超时：手机中途不再发 DATA 也不能一直挂着 .part
        session->recvTimer = new QTimer(this);
        session->recvTimer->setSingleShot(true);
        connect(session->recvTimer, &QTimer::timeout, this, &DeviceSyncServer::onReceiveTimeout);

        m_sessions.insert(socket, session);
        connect(socket, &QTcpSocket::readyRead, this, &DeviceSyncServer::onReadyRead);
        connect(socket, &QTcpSocket::disconnected, this, &DeviceSyncServer::onDisconnected);

        emit clientConnected(session->remote);
        emit logMessage(QStringLiteral("设备已连接: %1").arg(session->remote));
    }
}

void DeviceSyncServer::onReadyRead()
{
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    Session *session = sessionOf(socket);
    if (!session)
        return;

    session->buffer.append(socket->readAll());

    while (!session->closing) {
        if (!session->helloDone) {
            if (session->buffer.size() < kHeaderSize)
                return;
            // 首帧必须是 HELLO
            if (quint8(session->buffer.at(5)) != msg::kHello) {
                reject(session, error_code::kNotPaired, QStringLiteral("首帧必须是 HELLO"));
                return;
            }
        } else if (!session->peerKnown && session->buffer.size() >= kHeaderSize
                   && quint8(session->buffer.at(5)) == msg::kAuth) {
            reject(session, error_code::kNotPaired, QStringLiteral("设备未配对"));
            return;
        }

        const QByteArray *key =
            (session->helloDone && !session->key.isEmpty()) ? &session->key : nullptr;

        Frame frame;
        QString error;
        quint16 code = error_code::kOk;
        const FrameCodec::ParseResult result =
            FrameCodec::parseBuffer(&session->buffer, key, &frame, &error, &code);

        if (result == FrameCodec::ParseResult::NeedMore)
            return;
        if (result == FrameCodec::ParseResult::Error) {
            reject(session, code == error_code::kOk ? error_code::kIoError : code, error);
            return;
        }

        handleFrame(session, frame);
        if (!m_sessions.contains(socket))
            return;
    }
}

void DeviceSyncServer::handleFrame(Session *session, const Frame &frame)
{
    switch (frame.type) {
    case msg::kHello:
        handleHello(session, frame);
        return;
    case msg::kPairReq:
        handlePairReq(session, frame);
        return;
    case msg::kAuth:
        handleAuth(session, frame);
        return;
    default:
        break;
    }

    if (!session->authenticated) {
        reject(session, error_code::kNotPaired, QStringLiteral("尚未完成配对或鉴权"));
        return;
    }

    switch (frame.type) {
    case msg::kOffer:
        handleOffer(session, frame);
        return;
    case msg::kAccept:
        handleAccept(session, frame);
        return;
    case msg::kData:
        handleData(session, frame);
        return;
    case msg::kDataAck:
        handleDataAck(session, frame);
        return;
    case msg::kDone:
        handleDone(session, frame);
        return;
    case msg::kResult:
        handleResult(session, frame);
        return;
    case msg::kCancel:
        handleCancel(session, frame);
        return;
    case msg::kError:
        handlePeerError(session, frame);
        return;
    default:
        break;
    }

    send(session, msg::kError,
         messages::error(error_code::kIoError, QStringLiteral("暂不支持的消息")), true);
}

void DeviceSyncServer::handleHello(Session *session, const Frame &frame)
{
    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        reject(session, error_code::kIoError, QStringLiteral("HELLO 不是合法 JSON"));
        return;
    }

    const QString devId = obj.value(keyOf(json_key::kDevId)).toString();
    const QString name = obj.value(keyOf(json_key::kName)).toString();
    const QString nonce = obj.value(keyOf(json_key::kNonce)).toString();
    const int version = obj.value(keyOf(json_key::kProtoVer)).toInt();

    if (version != int(kVersion)) {
        reject(session, error_code::kBadVersion, QStringLiteral("协议版本不一致"));
        return;
    }
    if (devId.isEmpty() || nonce.size() != kNonceSize * 2) {
        reject(session, error_code::kIoError, QStringLiteral("HELLO 字段缺失"));
        return;
    }
    if (devId == selfDevId()) {
        reject(session, error_code::kNotPaired, QStringLiteral("不能与自身配对"));
        return;
    }

    session->clientDevId = devId;
    session->clientName = name.isEmpty() ? QStringLiteral("Android 设备") : name;
    session->clientNonce = nonce;
    session->serverNonce = PairingCrypto::randomHex(kNonceSize);

    session->peerKnown = m_store.contains(devId);
    session->key = session->peerKnown ? m_store.peer(devId).key
                                      : PairingCrypto::longTermKey(m_pairingCode, devId, selfDevId());
    session->helloDone = true;

    send(session, msg::kHelloAck,
         messages::helloAck(selfDevId(), m_store.selfName(), session->serverNonce,
                            !session->peerKnown),
         false);
}

void DeviceSyncServer::handlePairReq(Session *session, const Frame &frame)
{
    if (m_pairingCode.isEmpty()) {
        reject(session, error_code::kPairCodeExpired, QStringLiteral("配对码已失效"));
        return;
    }

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        reject(session, error_code::kIoError, QStringLiteral("PAIR_REQ 不是合法 JSON"));
        return;
    }

    const QString devId = obj.value(keyOf(json_key::kDevId)).toString();
    const QString proof = obj.value(keyOf(json_key::kProof)).toString();
    if (devId != session->clientDevId) {
        reject(session, error_code::kAuthFailed, QStringLiteral("dev_id 与 HELLO 不一致"));
        return;
    }

    const QByteArray expect =
        PairingCrypto::pairProof(session->key, session->clientNonce, session->serverNonce);
    if (!PairingCrypto::constantTimeEquals(expect, PairingCrypto::unhex(proof))) {
        reject(session, error_code::kAuthFailed, QStringLiteral("配对码错误"));
        return;
    }

    Peer peer;
    peer.devId = session->clientDevId;
    peer.name = session->clientName;
    peer.lastIp = session->socket->peerAddress().toString();
    peer.port = session->socket->peerPort();
    peer.key = session->key;
    peer.pairedAt = QDateTime::currentMSecsSinceEpoch();
    m_store.upsert(peer);
    m_store.save();

    session->peerKnown = true;
    session->authenticated = true;
    session->timer->stop();

    send(session, msg::kPairOk,
         messages::pairOk(selfDevId(),
                          PairingCrypto::hex(PairingCrypto::pairOkProof(
                              session->key, session->clientNonce, session->serverNonce))),
         true);
    emit peerPaired(peer.devId, peer.name);
    emit logMessage(QStringLiteral("已配对设备: %1 (%2)").arg(peer.name, peer.devId));
    emit connectionChanged();
}

void DeviceSyncServer::handleAuth(Session *session, const Frame &frame)
{
    if (!session->peerKnown) {
        reject(session, error_code::kNotPaired, QStringLiteral("设备未配对"));
        return;
    }

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        reject(session, error_code::kIoError, QStringLiteral("AUTH 不是合法 JSON"));
        return;
    }

    const QString proof = obj.value(keyOf(json_key::kProof)).toString();
    const QByteArray expect =
        PairingCrypto::authProof(session->key, session->clientNonce, session->serverNonce);
    if (!PairingCrypto::constantTimeEquals(expect, PairingCrypto::unhex(proof))) {
        reject(session, error_code::kAuthFailed, QStringLiteral("鉴权失败"));
        return;
    }

    session->authenticated = true;
    session->timer->stop();

    Peer peer = m_store.peer(session->clientDevId);
    peer.lastIp = session->socket->peerAddress().toString();
    peer.port = session->socket->peerPort();
    m_store.upsert(peer);
    m_store.save();

    send(session, msg::kAuthOk, messages::authOk(true, error_code::kOk), true);
    emit logMessage(QStringLiteral("设备鉴权通过: %1").arg(session->remote));
    emit connectionChanged();
}

// ---------------------------------------------------------------- 文件接收

void DeviceSyncServer::handleOffer(Session *session, const Frame &frame)
{
    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        send(session, msg::kError,
             messages::error(error_code::kIoError, QStringLiteral("OFFER 不是合法 JSON")), true);
        return;
    }

    if (session->transfer.active || session->offer.active) {
        send(session, msg::kError,
             messages::error(error_code::kBusy, QStringLiteral("已有文件正在接收，请稍后再发")),
             true);
        return;
    }
    // 同一个方向的 DATA 帧不带 tid，本端正在发送时不能再接收
    if (session->send.state != SendState::Idle) {
        send(session, msg::kError,
             messages::error(error_code::kBusy, QStringLiteral("电脑端正在向手机发送文件，请稍后再发")),
             true);
        return;
    }

    const QString tid = obj.value(keyOf(json_key::kTid)).toString();
    // 显示名只留文件名：防止对端传 "..\..\x" 这类路径
    const QString originName =
        QFileInfo(obj.value(keyOf(json_key::kOriginName)).toString()).fileName().trimmed();
    const int type = obj.value(keyOf(json_key::kType)).toInt();
    const qint64 size = static_cast<qint64>(obj.value(keyOf(json_key::kSize)).toDouble());
    const QString sha = obj.value(keyOf(json_key::kSha256)).toString().toLower();

    if (tid.isEmpty() || tid.size() > kMaxTidLength) {
        send(session, msg::kError,
             messages::error(error_code::kIoError, QStringLiteral("tid 非法")), true);
        return;
    }
    if (originName.isEmpty()) {
        send(session, msg::kError,
             messages::error(error_code::kIoError, QStringLiteral("文件名为空")), true);
        return;
    }
    // 1=图片 2=视频 3=文档 4=漫画同步包，与两端命名规则一致
    if (type < kTypeImage || type > kTypeComicPackage) {
        send(session, msg::kError,
             messages::error(error_code::kUnsupportedType, QStringLiteral("不支持的文件类型")),
             true);
        return;
    }
    if (size <= 0 || size > kMaxFileSize) {
        send(session, msg::kError,
             messages::error(error_code::kFileTooLarge, QStringLiteral("文件大小非法")), true);
        return;
    }
    if (!isSha256Hex(sha)) {
        send(session, msg::kError,
             messages::error(error_code::kIoError, QStringLiteral("sha256 非法")), true);
        return;
    }
    if (m_unlockedProvider && !m_unlockedProvider()) {
        send(session, msg::kError,
             messages::error(error_code::kLocked,
                             QStringLiteral("电脑端相册未解锁，请先在电脑上解锁后重发")),
             true);
        return;
    }

    // P0-8：校验通过后不立刻接收，先挂起等电脑端用户点“接收”。
    // 此时不创建临时文件，30 秒内没有操作就自动拒绝（onOfferTimeout）。
    session->offer.active = true;
    session->offer.tid = tid;
    session->offer.originName = originName;
    session->offer.type = type;
    session->offer.size = size;
    session->offer.sha256 = sha;
    session->offerTimer->start(kOfferTimeoutMs);

    // P0-10：自动接收打开时直接开始收，省去手机批量发送时逐个点“接收”
    if (m_autoAccept) {
        emit logMessage(QStringLiteral("自动接收 %1（%2 字节，type=%3）")
                            .arg(originName)
                            .arg(size)
                            .arg(type));
        beginReceive(session);
        return;
    }

    emit incomingOfferChanged();
    emit incomingOfferReceived(originName, type, size, session->clientName);
    emit logMessage(QStringLiteral("收到发送请求 %1（%2 字节，type=%3），等待电脑端确认")
                        .arg(originName)
                        .arg(size)
                        .arg(type));
}

// 从手机来的 OFFER 已经校验通过，但用户还没点“接收”
DeviceSyncServer::Session *DeviceSyncServer::sessionWithPendingOffer() const
{
    for (Session *session : m_sessions) {
        if (session->offer.active && !session->closing)
            return session;
    }
    return nullptr;
}

bool DeviceSyncServer::incomingOfferPending() const
{
    return sessionWithPendingOffer() != nullptr;
}

QString DeviceSyncServer::incomingOfferName() const
{
    Session *session = sessionWithPendingOffer();
    return session ? session->offer.originName : QString();
}

qint64 DeviceSyncServer::incomingOfferSize() const
{
    Session *session = sessionWithPendingOffer();
    return session ? session->offer.size : 0;
}

QString DeviceSyncServer::incomingOfferSource() const
{
    Session *session = sessionWithPendingOffer();
    return session ? session->clientName : QString();
}

void DeviceSyncServer::acceptIncoming()
{
    Session *session = sessionWithPendingOffer();
    if (!session)
        return;
    beginReceive(session);
}

void DeviceSyncServer::setAutoAccept(bool value)
{
    if (m_autoAccept == value)
        return;
    m_autoAccept = value;
    QSettings().setValue(QStringLiteral("sync/autoAccept"), value);
    emit autoAcceptChanged();
    emit logMessage(value ? QStringLiteral("已开启自动接收手机文件")
                          : QStringLiteral("已关闭自动接收，来文件时需要手动确认"));
}

void DeviceSyncServer::rejectIncoming()
{
    Session *session = sessionWithPendingOffer();
    if (!session)
        return;
    clearPendingOffer(session, true, QStringLiteral("电脑端拒绝了接收"));
}

// 用户点了“接收”：现在才建临时文件并回 ACCEPT
void DeviceSyncServer::beginReceive(Session *session)
{
    if (!session->offer.active)
        return;
    if (session->offerTimer)
        session->offerTimer->stop();

    const QString tid = session->offer.tid;
    const QString originName = session->offer.originName;
    const int type = session->offer.type;
    const qint64 size = session->offer.size;
    const QString sha = session->offer.sha256;

    // <dataRoot>/inbox/.incoming/<tid>.part，校验通过后再改名入库
    const QString incomingDir = QDir(inboxDir()).filePath(QStringLiteral(".incoming"));
    if (!QDir().mkpath(incomingDir)) {
        clearPendingOffer(session, false, QString());
        send(session, msg::kError,
             messages::error(error_code::kIoError, QStringLiteral("无法创建接收目录")), true);
        return;
    }

    Transfer &t = session->transfer;
    t.active = true;
    t.tid = tid;
    t.originName = originName;
    t.type = type;
    t.size = size;
    t.sha256 = sha;
    t.received = 0;
    t.partPath = QDir(incomingDir).filePath(tid + QStringLiteral(".part"));
    t.hash.reset();
    t.file.setFileName(t.partPath);
    if (!t.file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString message = QStringLiteral("无法写入接收文件: ") + t.file.errorString();
        resetTransfer(session, false);
        clearPendingOffer(session, false, QString());
        send(session, msg::kError, messages::error(error_code::kIoError, message), true);
        return;
    }

    // 状态从“待确认”切到“接收中”，通知 QML 收起弹窗
    session->offer = PendingOffer();
    emit incomingOfferChanged();

    send(session, msg::kAccept, messages::accept(tid, true, QString()), true);
    // 开始接收后若 60 秒没有新 DATA，视为对端掉线（避免 .part 永远挂着）
    if (session->recvTimer)
        session->recvTimer->start(kReadTimeoutMs);
    emit logMessage(QStringLiteral("已同意接收 %1（%2 字节，type=%3）")
                        .arg(originName)
                        .arg(size)
                        .arg(type));
}

// 清掉待确认状态；notifyPeer=true 时回 ACCEPT accepted=false
void DeviceSyncServer::clearPendingOffer(Session *session, bool notifyPeer, const QString &reason)
{
    if (!session->offer.active)
        return;
    if (session->offerTimer)
        session->offerTimer->stop();

    const QString tid = session->offer.tid;
    const QString originName = session->offer.originName;
    session->offer = PendingOffer();

    if (notifyPeer && !session->closing && session->socket) {
        send(session, msg::kAccept, messages::accept(tid, false, reason), true);
    }
    emit incomingOfferChanged();
    if (!reason.isEmpty())
        emit logMessage(QStringLiteral("已拒绝接收 %1：%2").arg(originName, reason));
}

void DeviceSyncServer::onOfferTimeout()
{
    auto *timer = qobject_cast<QTimer *>(sender());
    if (!timer)
        return;

    for (Session *session : std::as_const(m_sessions)) {
        if (session->offerTimer != timer || !session->offer.active)
            continue;
        // 30 秒无人操作：自动拒绝，避免手机端一直挂着等待
        clearPendingOffer(session, true, QStringLiteral("等待确认超时，已自动拒绝"));
        return;
    }
}

void DeviceSyncServer::onReceiveTimeout()
{
    auto *timer = qobject_cast<QTimer *>(sender());
    if (!timer)
        return;

    for (Session *session : std::as_const(m_sessions)) {
        if (session->recvTimer != timer || !session->transfer.active)
            continue;
        // 长时间收不到 DATA：清理 .part 并通知对端，不关闭连接
        abortTransfer(session, error_code::kTimeout,
                      QStringLiteral("接收超时，连接可能已断开"));
        return;
    }
}

void DeviceSyncServer::handleData(Session *session, const Frame &frame)
{
    Transfer &t = session->transfer;
    if (!t.active || !t.file.isOpen()) {
        send(session, msg::kError,
             messages::error(error_code::kBusy, QStringLiteral("没有进行中的传输")), true);
        return;
    }

    const qint64 next = t.received + frame.payload.size();
    if (next > t.size) {
        abortTransfer(session, error_code::kIoError, QStringLiteral("收到的数据超过声明大小"));
        return;
    }
    if (t.file.write(frame.payload) != frame.payload.size()) {
        abortTransfer(session, error_code::kIoError, QStringLiteral("写入磁盘失败"));
        return;
    }

    t.hash.addData(frame.payload);
    t.received = next;
    // 每收到一块就重置接收空闲计时
    if (session->recvTimer)
        session->recvTimer->start(kReadTimeoutMs);

    send(session, msg::kDataAck, messages::dataAck(t.received), true);
    emit transferProgress(t.originName, t.received, t.size);
}

void DeviceSyncServer::handleDone(Session *session, const Frame &frame)
{
    Transfer &t = session->transfer;
    if (!t.active) {
        send(session, msg::kError,
             messages::error(error_code::kBusy, QStringLiteral("没有进行中的传输")), true);
        return;
    }

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        abortTransfer(session, error_code::kIoError, QStringLiteral("DONE 不是合法 JSON"));
        return;
    }

    const QString tid = obj.value(keyOf(json_key::kTid)).toString();
    if (!tid.isEmpty() && tid != t.tid) {
        abortTransfer(session, error_code::kIoError, QStringLiteral("tid 不匹配"));
        return;
    }

    // 先把落盘内容刷到磁盘，Windows 下未关闭的文件无法改名
    t.file.flush();
    t.file.close();

    const QString actual = QString::fromLatin1(t.hash.result().toHex());
    const QString originName = t.originName;
    const int type = t.type;
    const qint64 size = t.size;
    const QString partPath = t.partPath;

    if (t.received != t.size || actual != t.sha256) {
        const QString message = QStringLiteral("校验失败（收到 %1/%2 字节）")
                                    .arg(t.received)
                                    .arg(t.size);
        resetTransfer(session, true);
        send(session, msg::kResult,
             messages::result(tid, false, error_code::kChecksumMismatch, message), true);
        emit logMessage(QStringLiteral("接收 %1 失败：%2").arg(originName, message));
        return;
    }

    int recordId = -1;
    QString error;

    // 校验通过：把 .part 从 .incoming 暂存目录挪进 inbox/，再由入库回调改名成 blob
    const QString stagedPath = QDir(inboxDir()).filePath(t.tid + QStringLiteral(".part"));
    if (!QFile::rename(partPath, stagedPath)) {
        resetTransfer(session, true);
        send(session, msg::kResult,
             messages::result(tid, false, error_code::kIoError,
                              QStringLiteral("移动接收文件到 inbox 失败")),
             true);
        emit logMessage(QStringLiteral("接收 %1 失败：移动到 inbox 失败").arg(originName));
        return;
    }
    t.partPath = stagedPath;

    if (!m_importHandler) {
        error = QStringLiteral("电脑端未设置入库回调");
    }
    const bool imported =
        m_importHandler && m_importHandler(t.partPath, originName, type, &recordId, &error);
    // 导入成功时 .part 已被改名为 blob 名，不能再删
    resetTransfer(session, !imported);

    if (!imported) {
        send(session, msg::kResult,
             messages::result(tid, false, error_code::kIoError,
                              error.isEmpty() ? QStringLiteral("入库失败") : error),
             true);
        emit logMessage(QStringLiteral("接收 %1 入库失败：%2").arg(originName, error));
        return;
    }

    send(session, msg::kResult,
         messages::result(tid, true, error_code::kOk, QStringLiteral("已保存到私密相册")), true);
    emit logMessage(QStringLiteral("接收完成 %1 -> record %2").arg(originName).arg(recordId));
    emit fileReceived(originName, type, size, recordId);
}

void DeviceSyncServer::handleCancel(Session *session, const Frame &frame)
{
    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    const QString reason = ok ? obj.value(keyOf(json_key::kReason)).toString() : QString();

    if (session->offer.active) {
        // 手机主动撤回 OFFER：只清本地待确认状态，不必再回 ACCEPT
        const QString originName = session->offer.originName;
        clearPendingOffer(session, false, QString());
        emit logMessage(QStringLiteral("对端取消了 %1 的发送").arg(originName));
    }

    if (session->transfer.active) {
        const QString originName = session->transfer.originName;
        resetTransfer(session, true);
        emit logMessage(QStringLiteral("对端取消了 %1 的发送%2")
                            .arg(originName, reason.isEmpty() ? QString()
                                                              : QStringLiteral("：") + reason));
    }

    if (session->send.state != SendState::Idle) {
        // 对端已经取消，这里只需要清理本地状态，不再回 CANCEL
        const QString originName = session->send.originName;
        resetSend(session);
        const QString message = reason.isEmpty() ? QStringLiteral("手机取消了接收")
                                                 : QStringLiteral("手机取消了接收：") + reason;
        emit logMessage(QStringLiteral("发送 %1 中断：%2").arg(originName, message));
        m_sendActive = false;
        m_sendPercent = 0;
        m_sendStatus = QStringLiteral("发送失败：") + message;
        publishSendProgress();
        emit sendFinished(false, message);
        advanceSendQueue(false);
    }
}

// ---------------------------------------------------------------- 文件发送

bool DeviceSyncServer::peerConnected() const
{
    for (Session *session : m_sessions) {
        if (session->authenticated && !session->closing)
            return true;
    }
    return false;
}

QString DeviceSyncServer::connectedPeerName() const
{
    for (Session *session : m_sessions) {
        if (session->authenticated && !session->closing)
            return session->clientName;
    }
    return QString();
}

bool DeviceSyncServer::sendFile(const QString &path, const QString &originName, int type)
{
    return sendFileEx(path, originName, type, QString());
}

bool DeviceSyncServer::sendFileEx(const QString &path, const QString &originName, int type,
                                  const QString &mode, int remaining)
{
    SendJob job;
    job.path = path;
    job.originName = originName;
    job.type = type;
    job.mode = mode;
    job.remaining = remaining;
    return beginSendJob(job);
}

int DeviceSyncServer::sendFiles(const QVariantList &items)
{
    if (!m_unlockedProvider || !m_unlockedProvider()) {
        emit sendFinished(false, QStringLiteral("电脑端相册未解锁，请先解锁再发送"));
        return 0;
    }

    Session *target = nullptr;
    for (Session *session : m_sessions) {
        if (session->authenticated && !session->closing) {
            target = session;
            break;
        }
    }
    if (!target) {
        emit sendFinished(false, QStringLiteral("手机尚未连接，请在手机上打开 App 并连接电脑"));
        return 0;
    }

    int queued = 0;
    for (const QVariant &value : items) {
        const QVariantMap map = value.toMap();
        SendJob job;
        job.path = map.value(QStringLiteral("path")).toString();
        job.originName = map.value(QStringLiteral("name")).toString().trimmed();
        job.type = map.value(QStringLiteral("type")).toInt();

        const QFileInfo info(job.path);
        if (!info.exists() || !info.isFile())
            continue;
        if (info.size() <= 0 || info.size() > kMaxFileSize)
            continue;
        if (job.type < kTypeImage || job.type > kTypeComicPackage)
            continue;
        if (job.originName.isEmpty())
            job.originName = info.fileName();

        m_sendQueue.append(job);
        ++queued;
    }

    if (queued == 0) {
        emit sendFinished(false, QStringLiteral("选中的文件都无法发送（不存在或超过 10 GB）"));
        return 0;
    }

    m_batchTotal += queued;
    emit logMessage(QStringLiteral("批量发送：入队 %1 个文件，共 %2 个")
                        .arg(queued)
                        .arg(m_batchTotal));
    if (target->send.state == SendState::Idle)
        startNextQueuedSend();
    return queued;
}

void DeviceSyncServer::startNextQueuedSend()
{
    if (m_sendQueue.isEmpty()) {
        m_batchTotal = 0;
        m_batchDone = 0;
        return;
    }

    Session *target = nullptr;
    for (Session *session : m_sessions) {
        if (session->authenticated && !session->closing) {
            target = session;
            break;
        }
    }
    if (!target) {
        const int remain = m_sendQueue.size();
        m_sendQueue.clear();
        m_batchTotal = 0;
        m_batchDone = 0;
        emit logMessage(QStringLiteral("手机已断开，批量发送中止，剩余 %1 个").arg(remain));
        emit sendFinished(false, QStringLiteral("手机已断开，剩余 %1 个未发送").arg(remain));
        return;
    }

    const SendJob job = m_sendQueue.takeFirst();
    // 本批里当前文件之后还剩几个，交给 OFFER 让手机一次确认后连续收
    SendJob queuedJob = job;
    queuedJob.remaining = m_sendQueue.size();
    ++m_batchDone;
    if (!beginSendJob(queuedJob)) {
        const int remain = m_sendQueue.size();
        m_sendQueue.clear();
        m_batchTotal = 0;
        m_batchDone = 0;
        if (remain > 0)
            emit sendFinished(false, QStringLiteral("批量发送中止，剩余 %1 个未发送").arg(remain));
    }
}

void DeviceSyncServer::advanceSendQueue(bool lastOk)
{
    if (m_sendQueue.isEmpty()) {
        m_batchTotal = 0;
        m_batchDone = 0;
        return;
    }
    if (!lastOk) {
        const int remain = m_sendQueue.size();
        m_sendQueue.clear();
        m_batchTotal = 0;
        m_batchDone = 0;
        emit logMessage(QStringLiteral("批量发送中止，剩余 %1 个未发送").arg(remain));
        emit sendFinished(false, QStringLiteral("批量发送中止，剩余 %1 个未发送").arg(remain));
        return;
    }
    startNextQueuedSend();
}

bool DeviceSyncServer::beginSendJob(const SendJob &job)
{
    auto failed = [this](const QString &message) {
        emit sendFinished(false, message);
        return false;
    };

    if (!m_unlockedProvider || !m_unlockedProvider())
        return failed(QStringLiteral("电脑端相册未解锁，请先解锁再发送"));

    Session *target = nullptr;
    for (Session *session : m_sessions) {
        if (session->authenticated && !session->closing) {
            target = session;
            break;
        }
    }
    if (!target)
        return failed(QStringLiteral("手机尚未连接，请在手机上打开 App 并连接电脑"));
    if (target->transfer.active || target->offer.active || target->send.state != SendState::Idle)
        return failed(QStringLiteral("已有传输任务，请稍后再发"));

    const QFileInfo info(job.path);
    if (!info.exists() || !info.isFile())
        return failed(QStringLiteral("文件不存在，可能已被移走"));
    if (info.size() <= 0)
        return failed(QStringLiteral("文件是空的"));
    if (info.size() > kMaxFileSize)
        return failed(QStringLiteral("文件超过 10 GB，暂不支持"));
    if (job.type < kTypeImage || job.type > kTypeComicPackage)
        return failed(QStringLiteral("不支持的文件类型"));

    QString name = QFileInfo(job.originName).fileName().trimmed();
    if (name.isEmpty())
        name = info.fileName();

    SendTask &t = target->send;
    t.state = SendState::Hashing;
    t.tid = newTransferId();
    t.path = info.absoluteFilePath();
    t.originName = name;
    t.type = job.type;
    t.mode = job.mode;
    t.remaining = job.remaining;
    t.size = info.size();
    t.sha256.clear();
    t.sent = 0;
    t.acked = 0;
    t.hash.reset();
    t.file.setFileName(t.path);
    if (!t.file.open(QIODevice::ReadOnly)) {
        const QString message = QStringLiteral("无法读取文件: ") + t.file.errorString();
        resetSend(target);
        return failed(message);
    }

    emit logMessage(QStringLiteral("准备发送 %1（%2 字节，type=%3，mode=%4）")
                        .arg(name)
                        .arg(t.size)
                        .arg(job.type)
                        .arg(job.mode.isEmpty() ? QStringLiteral("replace-all") : job.mode));
    // 状态行先显示“准备中”，进度条从 0 开始；批量时带上第几个
    m_sendActive = true;
    m_sendPercent = 0;
    m_sendStatus = m_batchTotal > 0
                       ? QStringLiteral("(%1/%2) 准备发送：%3")
                             .arg(m_batchDone)
                             .arg(m_batchTotal)
                             .arg(name)
                       : QStringLiteral("准备发送：") + name;
    publishSendProgress();
    emit sendStarted(name);
    // 先算整文件 sha256（OFFER 必须预置），分片读，不阻塞界面
    scheduleSend(target);
    return true;
}

void DeviceSyncServer::scheduleSend(Session *session)
{
    QTcpSocket *socket = session->socket;
    QTimer::singleShot(0, this, [this, socket]() {
        Session *current = sessionOf(socket);
        if (current)
            pumpSend(current);
    });
}

void DeviceSyncServer::pumpSend(Session *session)
{
    SendTask &t = session->send;
    if (t.state == SendState::Idle || session->closing)
        return;

    if (t.state == SendState::Hashing) {
        // 每轮只读 1MB：10 GB 文件也不能把主线程卡住
        const QByteArray chunk = t.file.read(1024 * 1024);
        if (!chunk.isEmpty()) {
            t.hash.addData(chunk);
            scheduleSend(session);
            return;
        }

        t.sha256 = QString::fromLatin1(t.hash.result().toHex());
        t.hash.reset();
        // 算完 sha 要回到文件头，接着按块发送
        if (!t.file.seek(0)) {
            failSend(session, QStringLiteral("读取文件失败"));
            return;
        }
        t.state = SendState::WaitingAccept;

        const qint64 mtime = QFileInfo(t.path).lastModified().toMSecsSinceEpoch();
        // remaining=本文件之后还在排队的数量，手机端据此"接收一次、连续收完"
        const int remaining = t.remaining;
        if (!send(session, msg::kOffer,
                  messages::offer(t.tid, t.originName, t.type, t.size, t.sha256, mtime,
                                  selfDevId(), t.mode, remaining),
                  true)) {
            failSend(session, QStringLiteral("发送请求失败，连接可能已断开"));
            return;
        }
        armSendTimer(session, kOfferTimeoutMs);
        emit logMessage(QStringLiteral("已向手机发送 OFFER，等待接受"));
        return;
    }

    if (t.state != SendState::Sending)
        return;

    // 未 ACK 的字节数达到 4 块就等 ACK 回来再发
    if (t.sent - t.acked >= kChunkSize * kMaxInflightChunks)
        return;
    if (t.sent >= t.size)
        return;

    const int want = int(qMin(kChunkSize, t.size - t.sent));
    const QByteArray chunk = t.file.read(want);
    if (chunk.size() != want) {
        failSend(session, QStringLiteral("读取文件失败"));
        return;
    }
    if (!send(session, msg::kData, chunk, true)) {
        failSend(session, QStringLiteral("传输中断，连接已断开"));
        return;
    }

    t.sent += chunk.size();
    const int percent = t.size > 0 ? int(t.sent * 100 / t.size) : 0;
    m_sendActive = true;
    m_sendPercent = qBound(0, percent, 100);
    m_sendStatus = QStringLiteral("正在发送 %1%（%2）").arg(m_sendPercent).arg(t.originName);
    publishSendProgress();
    emit sendProgress(t.originName, t.sent, t.size);
    scheduleSend(session);
}

void DeviceSyncServer::handleAccept(Session *session, const Frame &frame)
{
    SendTask &t = session->send;
    if (t.state != SendState::WaitingAccept) {
        send(session, msg::kError,
             messages::error(error_code::kBusy, QStringLiteral("没有待确认的发送")), true);
        return;
    }

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        failSend(session, QStringLiteral("ACCEPT 不是合法 JSON"));
        return;
    }

    const QString tid = obj.value(keyOf(json_key::kTid)).toString();
    if (!tid.isEmpty() && tid != t.tid) {
        failSend(session, QStringLiteral("tid 不匹配"));
        return;
    }
    if (!obj.value(keyOf(json_key::kAccepted)).toBool()) {
        const QString reason = obj.value(keyOf(json_key::kReason)).toString();
        failSend(session, reason.isEmpty() ? QStringLiteral("手机拒绝了接收")
                                           : QStringLiteral("手机拒绝接收：") + reason);
        return;
    }

    t.state = SendState::Sending;
    // OFFER 被接受后进入正式传输，状态行从“等待接受”切到百分比
    m_sendActive = true;
    m_sendPercent = 0;
    m_sendStatus = QStringLiteral("正在发送 0%（%1）").arg(t.originName);
    publishSendProgress();
    armSendTimer(session, kReadTimeoutMs);
    emit logMessage(QStringLiteral("手机已接受 %1，开始传输").arg(t.originName));
    scheduleSend(session);
}

void DeviceSyncServer::handleDataAck(Session *session, const Frame &frame)
{
    SendTask &t = session->send;
    if (t.state != SendState::Sending && t.state != SendState::WaitingResult)
        return;

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok)
        return;

    const qint64 received =
        static_cast<qint64>(obj.value(keyOf(json_key::kReceived)).toDouble());
    if (received > t.size) {
        failSend(session, QStringLiteral("确认字节数超过文件大小"));
        return;
    }
    t.acked = qMax(t.acked, received);
    // 手机端在解压/替换漫画目录期间会持续回 DATA_ACK 当心跳，等结果阶段一律用长超时续命
    armSendTimer(session, t.state == SendState::WaitingResult ? kResultTimeoutMs : kReadTimeoutMs);

    if (t.state == SendState::Sending && t.sent >= t.size && t.acked >= t.size) {
        // 全部数据都被确认，可以请求对端校验落盘
        if (!send(session, msg::kDone, messages::done(t.tid, t.sha256, t.size), true)) {
            failSend(session, QStringLiteral("发送完成通知失败，连接已断开"));
            return;
        }
        // 数据已送达。手机接下来要解压、写盘、替换目录，几分钟都正常；
        // 这段不再显示"正在发送 100%"，改成如实的两段式状态（界面算传输完成），
        // 内部仍留在 WaitingResult 等 RESULT：写盘失败要回报，批量队列也要等这一部落地
        t.state = SendState::WaitingResult;
        armSendTimer(session, kResultTimeoutMs);
        m_sendActive = false;
        m_sendPercent = 100;
        m_sendStatus = QStringLiteral("传输完成，手机正在导入：%1").arg(t.originName);
        publishSendProgress();
        emit logMessage(QStringLiteral("数据已全部送达 %1，等待手机写入结果").arg(t.originName));
        emit transferDone(t.originName);
        return;
    }

    scheduleSend(session);
}

void DeviceSyncServer::handleResult(Session *session, const Frame &frame)
{
    SendTask &t = session->send;
    if (t.state != SendState::WaitingResult) {
        // 迟到的 RESULT：本端已因超时结束等待（大漫画解压太久时可能出现），但手机端确实已落盘。
        // 这里不再回 ERROR —— 那句 ERROR 会让手机端把"已同步"覆盖成"失败"。
        bool lateOk = false;
        const QJsonObject lateObj = messages::parse(frame.payload, &lateOk);
        emit logMessage(
            QStringLiteral("收到迟到的结果（本端已超时结束等待）：%1 %2")
                .arg(lateOk && lateObj.value(keyOf(json_key::kOk)).toBool()
                         ? QStringLiteral("成功")
                         : QStringLiteral("失败"),
                     lateOk ? lateObj.value(keyOf(json_key::kMessage)).toString()
                            : QStringLiteral("payload 非法")));
        return;
    }

    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    if (!ok) {
        finishSend(session, false, QStringLiteral("RESULT 不是合法 JSON"));
        return;
    }

    const bool accepted = obj.value(keyOf(json_key::kOk)).toBool();
    const QString message = obj.value(keyOf(json_key::kMessage)).toString();
    if (!accepted) {
        finishSend(session, false,
                   message.isEmpty() ? QStringLiteral("手机未能保存文件") : message);
        return;
    }
    finishSend(session, true, QStringLiteral("已发送到手机"));
}

void DeviceSyncServer::handlePeerError(Session *session, const Frame &frame)
{
    bool ok = false;
    const QJsonObject obj = messages::parse(frame.payload, &ok);
    const QString message =
        ok ? obj.value(keyOf(json_key::kMessage)).toString() : QString();

    if (session->send.state != SendState::Idle) {
        failSend(session, message.isEmpty() ? QStringLiteral("手机端处理失败") : message);
        return;
    }
    emit logMessage(QStringLiteral("对端返回错误：%1")
                        .arg(message.isEmpty() ? QStringLiteral("未知") : message));
}

void DeviceSyncServer::onSendTimeout()
{
    auto *timer = qobject_cast<QTimer *>(sender());
    if (!timer)
        return;

    for (Session *session : std::as_const(m_sessions)) {
        if (session->sendTimer != timer)
            continue;
        switch (session->send.state) {
        case SendState::WaitingAccept:
            failSend(session, QStringLiteral("等待手机接受超时"));
            break;
        case SendState::Sending:
            failSend(session, QStringLiteral("传输超时，请检查网络"));
            break;
        case SendState::WaitingResult:
            // 数据已全部送达，只是手机端还没写完（大漫画解压 + 整体替换很慢）；
            // 这里不再笼统报"传输超时"，提示用户去手机上确认落盘结果
            failSend(session,
                     QStringLiteral("等待手机写入超时，请在手机上确认是否已同步完成"));
            break;
        case SendState::Hashing:
        case SendState::Idle:
            break;
        }
        return;
    }
}

void DeviceSyncServer::armSendTimer(Session *session, int timeoutMs)
{
    if (!session->sendTimer)
        return;
    session->sendTimer->start(timeoutMs);
}

void DeviceSyncServer::resetSend(Session *session)
{
    SendTask &t = session->send;
    if (t.state == SendState::Idle)
        return;

    if (session->sendTimer)
        session->sendTimer->stop();

    if (t.file.isOpen())
        t.file.close();
    t.state = SendState::Idle;
    t.tid.clear();
    t.path.clear();
    t.originName.clear();
    t.type = 0;
    t.mode.clear();
    t.size = 0;
    t.sha256.clear();
    t.file.setFileName(QString());
    t.hash.reset();
    t.sent = 0;
    t.acked = 0;
}

void DeviceSyncServer::failSend(Session *session, const QString &message)
{
    const QString originName = session->send.originName;
    // 已经进入 OFFER/DATA 阶段时告诉对端一声，让它清掉 .part；
    // WaitingResult 阶段数据已收完，手机端只会忽略这条 CANCEL，带上更安全也便于排查
    const bool notify = session->send.state == SendState::WaitingAccept
                        || session->send.state == SendState::Sending
                        || session->send.state == SendState::WaitingResult;
    if (notify && !session->closing && session->socket) {
        send(session, msg::kCancel, messages::cancel(session->send.tid, message), true);
    }
    resetSend(session);
    emit logMessage(QStringLiteral("发送 %1 失败：%2").arg(originName, message));
    m_sendActive = false;
    m_sendPercent = 0;
    m_sendStatus = QStringLiteral("发送失败：") + message;
    publishSendProgress();
    emit sendFinished(false, message);
    advanceSendQueue(false);
}

void DeviceSyncServer::finishSend(Session *session, bool ok, const QString &message)
{
    const QString originName = session->send.originName;
    resetSend(session);
    emit logMessage(QStringLiteral("发送 %1 %2：%3")
                        .arg(originName, ok ? QStringLiteral("完成") : QStringLiteral("失败"),
                             message));
    m_sendActive = false;
    m_sendPercent = ok ? 100 : 0;
    m_sendStatus = ok ? message : QStringLiteral("发送失败：") + message;
    publishSendProgress();
    emit sendFinished(ok, message);
    // 批量发送：这一项发完（成功继续下一项，失败清空剩余）
    advanceSendQueue(ok);
}

void DeviceSyncServer::publishSendProgress()
{
    emit sendProgressChanged();
}

QString DeviceSyncServer::newTransferId() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
}

void DeviceSyncServer::resetTransfer(Session *session, bool removePartFile)
{
    Transfer &t = session->transfer;
    if (session->recvTimer)
        session->recvTimer->stop();
    if (t.file.isOpen())
        t.file.close();
    if (removePartFile && !t.partPath.isEmpty())
        QFile::remove(t.partPath);

    t.active = false;
    t.tid.clear();
    t.originName.clear();
    t.type = 0;
    t.size = 0;
    t.sha256.clear();
    t.partPath.clear();
    t.file.setFileName(QString());
    t.received = 0;
    t.hash.reset();
}

void DeviceSyncServer::abortTransfer(Session *session, quint16 code, const QString &message)
{
    const QString originName = session->transfer.originName;
    resetTransfer(session, true);
    send(session, msg::kError, messages::error(code, message), true);
    emit logMessage(QStringLiteral("接收 %1 中断：%2").arg(originName, message));
}

bool DeviceSyncServer::send(Session *session, quint8 type, const QByteArray &payload, bool withTag)
{
    if (!session->socket || session->closing)
        return false;

    QString error;
    const bool ok = FrameCodec::write(session->socket, type, session->sendSeq++, payload,
                                      withTag ? &session->key : nullptr, &error);
    if (!ok) {
        emit logMessage(QStringLiteral("发送 %1 失败: %2").arg(int(type)).arg(error));
        session->closing = true;
        session->socket->disconnectFromHost();
        return false;
    }
    // 任何出站帧都算一次"对话进行中"，保活巡检据此决定要不要补 HEARTBEAT
    session->lastBeatMs = QDateTime::currentMSecsSinceEpoch();
    return true;
}

void DeviceSyncServer::reject(Session *session, quint16 code, const QString &message)
{
    if (session->closing)
        return;
    // ERROR 帧不带 tag：即便两端密钥不一致，对端也能读到错误码
    send(session, msg::kError, messages::error(code, message), false);
    session->closing = true;
    session->buffer.clear();
    if (session->socket) {
        session->socket->flush();
        session->socket->disconnectFromHost();
    }
    emit logMessage(QStringLiteral("拒绝 %1: [%2] %3").arg(session->remote).arg(code).arg(message));
}

void DeviceSyncServer::closeSession(Session *session)
{
    if (!session || m_retired.contains(session))
        return;

    m_sessions.remove(session->socket);
    emit clientDisconnected(session->remote);
    emit connectionChanged();

    // 断线时未完成的接收必须清理，不能留 .part 脏文件
    resetTransfer(session, true);

    // 待确认的 OFFER 也要收起，避免 QML 弹窗一直挂着
    if (session->offer.active) {
        session->offer = PendingOffer();
        emit incomingOfferChanged();
    }

    // 断线时未完成的发送也要收尾，否则界面会一直停在“等待手机接受”
    if (session->send.state != SendState::Idle) {
        const QString originName = session->send.originName;
        // 数据已全部送达、只是还在等手机写入结果：这时断线不能笼统说"失败"，
        // 手机端往往已经落盘成功，要让用户去手机上确认
        const bool dataDelivered = session->send.state == SendState::WaitingResult;
        resetSend(session);
        const QString reason =
            dataDelivered
                ? QStringLiteral("手机连接已断开（数据已全部送达，请在手机上确认是否已同步完成）")
                : QStringLiteral("手机连接已断开");
        emit logMessage(QStringLiteral("发送 %1 中断：%2").arg(originName, reason));
        m_sendActive = false;
        m_sendPercent = 0;
        m_sendStatus = QStringLiteral("发送失败：%1").arg(reason);
        publishSendProgress();
        emit sendFinished(false, reason);
    }

    // 断线时清掉未发出的批量队列（发送端已不在，留着也没人推进）
    if (!m_sendQueue.isEmpty()) {
        const int remain = m_sendQueue.size();
        m_sendQueue.clear();
        m_batchTotal = 0;
        m_batchDone = 0;
        emit logMessage(QStringLiteral("连接断开，批量发送剩余 %1 个已取消").arg(remain));
    }

    if (session->timer) {
        session->timer->stop();
        session->timer->deleteLater();
        session->timer = nullptr;
    }
    if (session->sendTimer) {
        session->sendTimer->stop();
        session->sendTimer->deleteLater();
        session->sendTimer = nullptr;
    }
    if (session->offerTimer) {
        session->offerTimer->stop();
        session->offerTimer->deleteLater();
        session->offerTimer = nullptr;
    }
    if (session->recvTimer) {
        session->recvTimer->stop();
        session->recvTimer->deleteLater();
        session->recvTimer = nullptr;
    }
    if (session->socket) {
        // 断开信号可能就是在 reject()/send() 的调用栈里发出的，
        // 先摘掉回调再 deleteLater，避免重入 closeSession
        session->socket->disconnect(this);
        session->socket->deleteLater();
        session->socket = nullptr;
    }

    // 不能立刻 delete：reject() 返回后调用栈仍可能读 session->remote，
    // 统一推迟到事件循环下一轮再释放
    m_retired.append(session);
    QTimer::singleShot(0, this, [this, session]() {
        if (m_retired.removeOne(session))
            delete session;
    });
}

void DeviceSyncServer::onDisconnected()
{
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    Session *session = sessionOf(socket);
    if (!session)
        return;
    emit logMessage(QStringLiteral("设备断开: %1（%2）")
                        .arg(session->remote,
                             socket ? socket->errorString() : QStringLiteral("未知原因")));
    closeSession(session);
}

void DeviceSyncServer::onHandshakeTimeout()
{
    auto *timer = qobject_cast<QTimer *>(sender());
    if (!timer)
        return;

    for (Session *session : std::as_const(m_sessions)) {
        if (session->timer == timer) {
            reject(session, error_code::kTimeout, QStringLiteral("握手超时"));
            return;
        }
    }
}

DeviceSyncServer::Session *DeviceSyncServer::sessionOf(QTcpSocket *socket) const
{
    return m_sessions.value(socket, nullptr);
}

} // namespace album::sync
