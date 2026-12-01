#include "core/devicesync/discovery.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QTimer>
#include <QUdpSocket>

#include <utility>

namespace album::sync {

namespace {
QString keyOf(const char *name)
{
    return QString::fromLatin1(name);
}
} // namespace

DeviceDiscovery::DeviceDiscovery(QString devId, QString name, quint16 tcpPort, QObject *parent)
    : QObject(parent)
    , m_devId(std::move(devId))
    , m_name(std::move(name))
    , m_tcpPort(tcpPort)
{
}

DeviceDiscovery::~DeviceDiscovery()
{
    stop();
}

bool DeviceDiscovery::start(quint16 udpPort)
{
    if (m_socket)
        return true;

    m_udpPort = udpPort;
    m_socket = new QUdpSocket(this);
    // 共享绑定：同一台机器上即使有别的实例（或模拟器转发）占用端口也能收到广播
    if (!m_socket->bind(QHostAddress::AnyIPv4, m_udpPort,
                        QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        emit logMessage(QStringLiteral("自动发现端口 %1 绑定失败：%2")
                            .arg(m_udpPort)
                            .arg(m_socket->errorString()));
        m_socket->deleteLater();
        m_socket = nullptr;
        return false;
    }

    connect(m_socket, &QUdpSocket::readyRead, this, &DeviceDiscovery::onReadyRead);

    // 传 0 时由系统分配端口（自检用），对外暴露真实端口
    m_udpPort = m_socket->localPort();

    // 手机端也会主动探测；PC 侧周期性广播保证手机一打开面板就能看到
    m_timer = new QTimer(this);
    m_timer->setInterval(kDiscoveryIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &DeviceDiscovery::broadcastOnce);
    m_timer->start();
    broadcastOnce();

    emit logMessage(QStringLiteral("自动发现已开启（UDP %1）").arg(m_udpPort));
    return true;
}

void DeviceDiscovery::stop()
{
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
    if (m_socket) {
        m_socket->close();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
}

bool DeviceDiscovery::isRunning() const
{
    return m_socket && m_socket->state() == QAbstractSocket::BoundState;
}

QByteArray DeviceDiscovery::payload() const
{
    QJsonObject obj;
    obj.insert(keyOf(json_key::kSvc), QString::fromLatin1(kDiscoveryService));
    obj.insert(keyOf(json_key::kDevId), m_devId);
    obj.insert(keyOf(json_key::kName), m_name.isEmpty() ? QStringLiteral("电脑") : m_name);
    obj.insert(keyOf(json_key::kPort), int(m_tcpPort));
    obj.insert(keyOf(json_key::kProtoVer), int(kVersion));
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

// Windows 对 255.255.255.255 只会挑一块网卡发；本机装了 VMware 虚拟网卡时，
// 广播可能被送到 VMnet，热点/手机反而收不到。这里按每块活动网卡的子网计算定向广播，
// 确保 WLAN 上也会发一份。
static QList<QHostAddress> ipv4BroadcastTargets()
{
    QList<QHostAddress> targets;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : interfaces) {
        const QNetworkInterface::InterfaceFlags flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            bool ipOk = false;
            const quint32 ip = entry.ip().toIPv4Address(&ipOk);
            bool maskOk = false;
            const quint32 mask = entry.netmask().toIPv4Address(&maskOk);
            if (!ipOk || !maskOk || mask == 0 || mask == 0xffffffffu)
                continue;
            // 跳过 169.254/16 这类自动私有地址，避免制造无意义广播
            if ((ip & 0xffff0000u) == 0xa9fe0000u)
                continue;
            QHostAddress target((ip & mask) | ~mask);
            if (!target.isNull() && !targets.contains(target))
                targets.append(target);
        }
    }
    return targets;
}

void DeviceDiscovery::broadcastOnce()
{
    if (!m_socket || m_tcpPort == 0)
        return;
    const QList<QHostAddress> targets = ipv4BroadcastTargets();
    if (targets.isEmpty()) {
        m_socket->writeDatagram(payload(), QHostAddress::Broadcast, m_udpPort);
        return;
    }
    for (const QHostAddress &target : targets)
        m_socket->writeDatagram(payload(), target, m_udpPort);
}

void DeviceDiscovery::onReadyRead()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        const QNetworkDatagram datagram = m_socket->receiveDatagram();
        const QJsonObject obj = QJsonDocument::fromJson(datagram.data()).object();

        // 只回应真正的发现探测，避免给无关广播回包
        if (obj.value(keyOf(json_key::kSvc)).toString()
            != QString::fromLatin1(kDiscoveryService)) {
            continue;
        }
        // 自己发出的广播会被本机回环收到，不要回自己
        if (obj.value(keyOf(json_key::kDevId)).toString() == m_devId)
            continue;

        m_socket->writeDatagram(payload(), datagram.senderAddress(), datagram.senderPort());
    }
}

} // namespace album::sync
