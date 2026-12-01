#pragma once

#include "core/devicesync/peerstore.h"
#include "core/devicesync/protocol.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QTcpServer;
class QTcpSocket;
class QTimer;

namespace album::sync {

// 手机 → PC 的连接入口：监听、握手、配对、鉴权，以及 P0-6 的单文件接收。
// 接收落盘：<dataRoot>/inbox/.incoming/<tid>.part -> 校验 sha256 -> 交给 Vault 入库。
class DeviceSyncServer : public QObject {
    Q_OBJECT
    // 供 QML 绑定：手机是否在线、在线设备名、本机配对码
    Q_PROPERTY(bool peerConnected READ peerConnected NOTIFY connectionChanged)
    Q_PROPERTY(QString peerName READ connectedPeerName NOTIFY connectionChanged)
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY pairingCodeChanged)
    // 供「设备同步」面板展示
    Q_PROPERTY(bool listening READ isListening NOTIFY connectionChanged)
    Q_PROPERTY(int pairedPeerCount READ pairedPeerCount NOTIFY connectionChanged)

    // P0-8：手机发来文件后必须先由电脑端用户确认（30 秒不点自动拒绝）
    Q_PROPERTY(bool incomingOfferPending READ incomingOfferPending NOTIFY incomingOfferChanged)
    Q_PROPERTY(QString incomingOfferName READ incomingOfferName NOTIFY incomingOfferChanged)
    Q_PROPERTY(qint64 incomingOfferSize READ incomingOfferSize NOTIFY incomingOfferChanged)
    Q_PROPERTY(QString incomingOfferSource READ incomingOfferSource NOTIFY incomingOfferChanged)
    // P0-10：自动接收。手机批量发送时逐个点“接收”太麻烦，打开后校验通过就直接开始收
    Q_PROPERTY(bool autoAccept READ autoAccept WRITE setAutoAccept NOTIFY autoAcceptChanged)

    // P0-8：发送进度/结果，供状态行直接绑定
    Q_PROPERTY(bool sendActive READ sendActive NOTIFY sendProgressChanged)
    Q_PROPERTY(QString sendStatus READ sendStatus NOTIFY sendProgressChanged)
    Q_PROPERTY(int sendPercent READ sendPercent NOTIFY sendProgressChanged)

public:
    // 由 main.cpp 注入的入库回调（Vault::importIncoming），返回 recordId 供上层刷新
    using ImportHandler = std::function<bool(const QString &tempPath, const QString &originName,
                                             int type, int *recordId, QString *error)>;
    using UnlockedProvider = std::function<bool()>;

    explicit DeviceSyncServer(const QString &dataRoot, QObject *parent = nullptr);
    ~DeviceSyncServer() override;

    bool start(quint16 port = kTcpPort);
    void stop();
    bool isListening() const;
    quint16 port() const;

    QString pairingCode() const { return m_pairingCode; }
    QString selfDevId() const { return m_store.selfDevId(); }
    QString selfName() const { return m_store.selfName(); }
    int pairedPeerCount() const { return m_store.peers().size(); }
    QStringList pairedPeerNames() const;
    QString peersFilePath() const { return m_peersFilePath; }
    QString inboxDir() const;

    void setImportHandler(ImportHandler handler) { m_importHandler = std::move(handler); }
    // 接收前检查电脑端相册是否已解锁（未解锁直接拒绝，不落临时文件）
    void setUnlockedProvider(UnlockedProvider provider) { m_unlockedProvider = std::move(provider); }

    // 自检/联调用：固定配对码，便于脚本复现
    void setPairingCodeForTest(const QString &code);

    // P0-7：PC → 手机发送单个文件。
    // 立即返回，进度与结果通过 sendProgress / sendFinished 抛出；
    // 失败原因也会走 sendFinished(false, 原因)，QML 无需解析返回值。
    Q_INVOKABLE bool sendFile(const QString &path, const QString &originName, int type);
    // 批量发送：items 里每项是 {path, name, type}，入队后一个接一个发送
    Q_INVOKABLE int sendFiles(const QVariantList &items);
    // 当前批次信息，QML 用来显示“第 k/n 个”
    Q_INVOKABLE bool batchSending() const { return m_batchTotal > 0; }
    // 带导入模式的发送：mode 为空=手机整体替换漫画目录；
    // "merge"=只补选中章节；"replace"=整部覆盖手机上同名漫画
    bool sendFileEx(const QString &path, const QString &originName, int type,
                    const QString &mode = QString(), int remaining = 0);
    bool peerConnected() const;
    QString connectedPeerName() const;

    // P0-8：人工确认接收。acceptIncoming 开始拉数据，rejectIncoming 回 ACCEPT(false)。
    Q_INVOKABLE void acceptIncoming();
    Q_INVOKABLE void rejectIncoming();

    bool incomingOfferPending() const;
    QString incomingOfferName() const;
    qint64 incomingOfferSize() const;
    QString incomingOfferSource() const;

    // P0-10：自动接收开关（QSettings 持久化，重启后保持）
    bool autoAccept() const { return m_autoAccept; }
    void setAutoAccept(bool value);

    bool sendActive() const { return m_sendActive; }
    QString sendStatus() const { return m_sendStatus; }
    int sendPercent() const { return m_sendPercent; }

signals:
    void peerPaired(const QString &devId, const QString &name);
    void clientConnected(const QString &remote);
    void clientDisconnected(const QString &remote);
    void fileReceived(const QString &originName, int type, qint64 size, int recordId);
    void transferProgress(const QString &originName, qint64 received, qint64 total);
    void sendStarted(const QString &originName);
    void sendProgress(const QString &originName, qint64 sent, qint64 total);
    void sendFinished(bool ok, const QString &message);
    // 数据已全部送达手机（DONE 已发出）：对用户来说"传输"到此结束，
    // 后面只是手机端解压/写盘，仍在等 RESULT 但界面不再显示"正在发送"
    void transferDone(const QString &originName);
    void connectionChanged();
    void pairingCodeChanged();
    // 待确认 OFFER 出现/消失时统一发这个信号，QML 只需监听一次
    void incomingOfferChanged();
    void autoAcceptChanged();
    void incomingOfferReceived(const QString &originName, int type, qint64 size,
                               const QString &sourceName);
    void sendProgressChanged();
    void logMessage(const QString &text);

private slots:
    void onNewConnection();
    void onReadyRead();
    void onDisconnected();
    void onHandshakeTimeout();
    void onSendTimeout();
    void onOfferTimeout();
    void onReceiveTimeout();

private:
    // 单连接同时只允许 1 个接收任务（协议约定 DATA 帧不带 tid/offset）
    struct Transfer {
        bool active = false;
        QString tid;
        QString originName;
        int type = 0;
        qint64 size = 0;
        QString sha256;
        QString partPath;
        QFile file;
        QCryptographicHash hash{ QCryptographicHash::Sha256 };
        qint64 received = 0;
    };

    // P0-7 发送状态机。与 Transfer 互斥：DATA 帧不带 tid，
    // 同一条连接同一时刻只能有一个方向在传文件。
    enum class SendState { Idle, Hashing, WaitingAccept, Sending, WaitingResult };

    struct SendTask {
        SendState state = SendState::Idle;
        QString tid;
        QString path;
        QString originName;
        int type = 0;
        // 漫画包导入方式："merge" / "replace" / 空（整体替换）
        QString mode;
        qint64 size = 0;
        QString sha256;
        QFile file;
        QCryptographicHash hash{ QCryptographicHash::Sha256 };
        qint64 sent = 0;
        qint64 acked = 0;
        // 本批次里这个文件之后还有几个，手机据此只确认一次并连续接收
        int remaining = 0;
    };

    // 批量发送队列里的一项（图片/视频/文档）
    struct SendJob {
        QString path;
        QString originName;
        int type = 0;
        QString mode;
        int remaining = 0;
    };

    // P0-8：校验通过但还没得到用户同意的 OFFER。
    // 此时不创建临时文件、不回 ACCEPT，30 秒内不点“接收”就自动拒绝。
    struct PendingOffer {
        bool active = false;
        QString tid;
        QString originName;
        int type = 0;
        qint64 size = 0;
        QString sha256;
    };

    struct Session {
        QTcpSocket *socket = nullptr;
        QByteArray buffer;
        QString remote;
        QString clientDevId;
        QString clientName;
        QString clientNonce;
        QString serverNonce;
        QByteArray key;
        bool peerKnown = false;
        bool helloDone = false;
        bool authenticated = false;
        bool closing = false;
        quint32 sendSeq = 1;
        // 最近一次给对端发帧的时刻，用于判断是否需要补保活帧
        qint64 lastBeatMs = 0;
        QTimer *timer = nullptr;
        QTimer *sendTimer = nullptr;
        QTimer *offerTimer = nullptr;
        QTimer *recvTimer = nullptr;
        Transfer transfer;
        PendingOffer offer;
        SendTask send;
    };

    void handleFrame(Session *session, const Frame &frame);
    void handleHello(Session *session, const Frame &frame);
    void handlePairReq(Session *session, const Frame &frame);
    void handleAuth(Session *session, const Frame &frame);
    void handleOffer(Session *session, const Frame &frame);
    void handleData(Session *session, const Frame &frame);
    void handleDone(Session *session, const Frame &frame);
    void handleCancel(Session *session, const Frame &frame);
    void handleAccept(Session *session, const Frame &frame);
    void handleDataAck(Session *session, const Frame &frame);
    void handleResult(Session *session, const Frame &frame);
    void handlePeerError(Session *session, const Frame &frame);

    // 发送驱动：每次都只做一小步（读 1MB 或写 1 块），不阻塞 UI 线程
    void pumpSend(Session *session);
    void scheduleSend(Session *session);
    void armSendTimer(Session *session, int timeoutMs);
    void resetSend(Session *session);
    void failSend(Session *session, const QString &message);
    void finishSend(Session *session, bool ok, const QString &message);
    // 发送队列：开始某一项 / 发完一项后推进 / 一次失败即中止剩余项
    bool beginSendJob(const SendJob &job);
    void startNextQueuedSend();
    void advanceSendQueue(bool lastOk);
    QString newTransferId() const;

    // 清理接收状态；removePartFile=true 时顺带删掉未完成的 .part
    void resetTransfer(Session *session, bool removePartFile);
    // 传输中途失败：清理 + 回 ERROR（不关闭连接，发送方还能继续用这条连接）
    void abortTransfer(Session *session, quint16 code, const QString &message);

    // P0-8：待确认 OFFER 的查找/清理/开始接收
    Session *sessionWithPendingOffer() const;
    void clearPendingOffer(Session *session, bool notifyPeer, const QString &reason);
    void beginReceive(Session *session);

    // 发送进度属性刷新（sendActive/sendStatus/sendPercent）
    void publishSendProgress();

    bool send(Session *session, quint8 type, const QByteArray &payload, bool withTag);
    void reject(Session *session, quint16 code, const QString &message);
    void closeSession(Session *session);
    Session *sessionOf(QTcpSocket *socket) const;
    QString newPairingCode() const;

    QTcpServer *m_server = nullptr;
    PeerStore m_store;
    QHash<QTcpSocket *, Session *> m_sessions;
    // 保活巡检定时器：给空闲会话补 HEARTBEAT，避免手机端 60 秒读超时自己断线
    QTimer *m_beatTimer = nullptr;
    // 已从 m_sessions 摘除、等待安全时机 delete 的会话（避免在信号回调里释放自己）
    QList<Session *> m_retired;
    QString m_dataRoot;
    QString m_peersFilePath;
    QString m_pairingCode;
    quint16 m_port = kTcpPort;
    ImportHandler m_importHandler;
    UnlockedProvider m_unlockedProvider;
    // 自动接收手机发来的文件（批量发送时免去逐个点确认）
    bool m_autoAccept = false;

    // P0-8 发送进度（QML 状态行绑定）
    bool m_sendActive = false;
    QString m_sendStatus;
    int m_sendPercent = 0;

    // 批量发送队列（图片/视频/文档），逐项串行
    QVector<SendJob> m_sendQueue;
    int m_batchTotal = 0;
    int m_batchDone = 0;
};

} // namespace album::sync
