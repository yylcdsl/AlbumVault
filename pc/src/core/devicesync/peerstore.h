#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace album::sync {

// 已配对设备
struct Peer {
    QString devId;
    QString name;
    QString lastIp;
    quint16 port = 0;
    QByteArray key;       // 32B 长期密钥，落盘时用 DPAPI 加密
    qint64 pairedAt = 0;
};

// 本机设备身份 + 已配对设备列表，持久化为 sync_peers.json
class PeerStore {
public:
    explicit PeerStore(QString filePath);

    void load();
    bool save() const;

    QString selfDevId() const { return m_selfDevId; }
    QString selfName() const { return m_selfName; }
    void setSelfName(const QString &name);

    QList<Peer> peers() const { return m_peers; }
    bool contains(const QString &devId) const;
    Peer peer(const QString &devId) const;
    void upsert(const Peer &peer);
    bool remove(const QString &devId);

private:
    QString m_filePath;
    QString m_selfDevId;
    QString m_selfName;
    QList<Peer> m_peers;
};

} // namespace album::sync
