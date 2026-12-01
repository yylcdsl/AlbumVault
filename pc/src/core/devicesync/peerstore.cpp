#include "core/devicesync/peerstore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>
#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif

namespace album::sync {

namespace {

#ifdef Q_OS_WIN
QByteArray dpapiProtect(const QByteArray &plain)
{
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain.constData()));
    in.cbData = static_cast<DWORD>(plain.size());

    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"AlbumVault sync peer", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return QByteArray();
    }
    const QByteArray result(reinterpret_cast<const char *>(out.pbData), int(out.cbData));
    LocalFree(out.pbData);
    return result;
}

QByteArray dpapiUnprotect(const QByteArray &blob)
{
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(blob.constData()));
    in.cbData = static_cast<DWORD>(blob.size());

    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return QByteArray();
    }
    const QByteArray result(reinterpret_cast<const char *>(out.pbData), int(out.cbData));
    LocalFree(out.pbData);
    return result;
}
#else
QByteArray dpapiProtect(const QByteArray &plain) { return plain; }
QByteArray dpapiUnprotect(const QByteArray &blob) { return blob; }
#endif

} // namespace

PeerStore::PeerStore(QString filePath)
    : m_filePath(std::move(filePath))
{
}

void PeerStore::load()
{
    m_peers.clear();
    m_selfDevId.clear();
    m_selfName.clear();

    QFile file(m_filePath);
    if (!file.exists()) {
        m_selfDevId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_selfName = QHostInfo::localHostName();
        return;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        m_selfDevId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_selfName = QHostInfo::localHostName();
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    m_selfDevId = root.value(QStringLiteral("self_dev_id")).toString();
    m_selfName = root.value(QStringLiteral("self_name")).toString();
    if (m_selfDevId.isEmpty())
        m_selfDevId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (m_selfName.isEmpty())
        m_selfName = QHostInfo::localHostName();

    const QJsonArray peers = root.value(QStringLiteral("peers")).toArray();
    for (const QJsonValue &value : peers) {
        const QJsonObject obj = value.toObject();
        Peer peer;
        peer.devId = obj.value(QStringLiteral("dev_id")).toString();
        peer.name = obj.value(QStringLiteral("name")).toString();
        peer.lastIp = obj.value(QStringLiteral("last_ip")).toString();
        peer.port = static_cast<quint16>(obj.value(QStringLiteral("port")).toInt());
        peer.pairedAt = static_cast<qint64>(obj.value(QStringLiteral("paired_at")).toDouble());

        const QByteArray keyHex = obj.value(QStringLiteral("key_enc")).toString().toLatin1();
        const QByteArray blob = QByteArray::fromBase64(keyHex);
        peer.key = blob.isEmpty() ? QByteArray() : dpapiUnprotect(blob);

        // 解密失败视为需要重新配对
        if (!peer.devId.isEmpty() && peer.key.size() == 32)
            m_peers.append(peer);
    }
}

bool PeerStore::save() const
{
    const QDir dir = QFileInfo(m_filePath).absoluteDir();
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath()))
        return false;

    QJsonArray peers;
    for (const Peer &peer : m_peers) {
        const QByteArray blob = dpapiProtect(peer.key);
        if (blob.isEmpty())
            continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("dev_id"), peer.devId);
        obj.insert(QStringLiteral("name"), peer.name);
        obj.insert(QStringLiteral("last_ip"), peer.lastIp);
        obj.insert(QStringLiteral("port"), int(peer.port));
        obj.insert(QStringLiteral("paired_at"), double(peer.pairedAt));
        obj.insert(QStringLiteral("key_enc"),
                   QString::fromLatin1(blob.toBase64()));
        peers.append(obj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("self_dev_id"), m_selfDevId);
    root.insert(QStringLiteral("self_name"), m_selfName);
    root.insert(QStringLiteral("peers"), peers);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

void PeerStore::setSelfName(const QString &name)
{
    m_selfName = name;
}

bool PeerStore::contains(const QString &devId) const
{
    for (const Peer &peer : m_peers) {
        if (peer.devId == devId)
            return true;
    }
    return false;
}

Peer PeerStore::peer(const QString &devId) const
{
    for (const Peer &peer : m_peers) {
        if (peer.devId == devId)
            return peer;
    }
    return Peer();
}

void PeerStore::upsert(const Peer &peer)
{
    for (int i = 0; i < m_peers.size(); ++i) {
        if (m_peers.at(i).devId == peer.devId) {
            m_peers[i] = peer;
            return;
        }
    }
    m_peers.append(peer);
}

bool PeerStore::remove(const QString &devId)
{
    for (int i = 0; i < m_peers.size(); ++i) {
        if (m_peers.at(i).devId == devId) {
            m_peers.removeAt(i);
            return true;
        }
    }
    return false;
}

} // namespace album::sync
