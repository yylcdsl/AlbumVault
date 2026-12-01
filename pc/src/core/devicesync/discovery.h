#pragma once

#include "core/devicesync/protocol.h"

#include <QObject>
#include <QString>

class QUdpSocket;
class QTimer;

namespace album::sync {

// P0-8：UDP 自动发现。
//
// PC 同时扮演两种角色：
//   1) 每 2 秒向 255.255.255.255:51235 广播一次自身信息；
//   2) 收到手机发来的探测（svc=album-sync）后，单播回一份同样的信息。
// 报文字段与 Android 端 discovery/PeerDiscovery.kt 完全一致：
//   {"svc":"album-sync","dev_id":"...","name":"...","port":51234,"proto_ver":1}
class DeviceDiscovery : public QObject {
    Q_OBJECT

public:
    DeviceDiscovery(QString devId, QString name, quint16 tcpPort, QObject *parent = nullptr);
    ~DeviceDiscovery() override;

    bool start(quint16 udpPort = kUdpPort);
    void stop();
    bool isRunning() const;
    quint16 udpPort() const { return m_udpPort; }

    void setTcpPort(quint16 port) { m_tcpPort = port; }
    void setDisplayName(const QString &name) { m_name = name; }

signals:
    void logMessage(const QString &text);

private slots:
    void onReadyRead();
    void broadcastOnce();

private:
    QByteArray payload() const;

    QUdpSocket *m_socket = nullptr;
    QTimer *m_timer = nullptr;
    QString m_devId;
    QString m_name;
    quint16 m_tcpPort = kTcpPort;
    quint16 m_udpPort = kUdpPort;
};

} // namespace album::sync
