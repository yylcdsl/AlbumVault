#include "core/devicesync/pairingcrypto.h"

#include "core/devicesync/protocol.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>

namespace album::sync {

QByteArray PairingCrypto::sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QByteArray PairingCrypto::hmacSha256(const QByteArray &key, const QByteArray &data)
{
    return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
}

QByteArray PairingCrypto::pbkdf2(const QByteArray &password, const QByteArray &salt,
                                 int iterations, int keyLength)
{
    if (iterations <= 0 || keyLength <= 0)
        return QByteArray();
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password, salt,
                                              iterations, static_cast<quint64>(keyLength));
}

bool PairingCrypto::constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

QByteArray PairingCrypto::randomBytes(int size)
{
    QByteArray out(size, '\0');
    for (int i = 0; i < size; ++i)
        out[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    return out;
}

QString PairingCrypto::randomHex(int size)
{
    return hex(randomBytes(size));
}

QByteArray PairingCrypto::longTermKey(const QString &pairCode, const QString &devIdA,
                                      const QString &devIdB)
{
    // 字典序小的在前，保证两端得到同样的盐
    const QString &first = (devIdA <= devIdB) ? devIdA : devIdB;
    const QString &second = (devIdA <= devIdB) ? devIdB : devIdA;
    const QByteArray salt = (first + second).toUtf8();
    return pbkdf2(pairCode.toUtf8(), salt, kPbkdf2Iterations, kKeySize);
}

QByteArray PairingCrypto::pairProof(const QByteArray &key, const QString &clientNonce,
                                    const QString &serverNonce)
{
    return hmacSha256(key, (QStringLiteral("PAIR|") + clientNonce + QLatin1Char('|')
                            + serverNonce).toUtf8());
}

QByteArray PairingCrypto::pairOkProof(const QByteArray &key, const QString &clientNonce,
                                      const QString &serverNonce)
{
    return hmacSha256(key, (QStringLiteral("PAIR_OK|") + serverNonce + QLatin1Char('|')
                            + clientNonce).toUtf8());
}

QByteArray PairingCrypto::authProof(const QByteArray &key, const QString &clientNonce,
                                    const QString &serverNonce)
{
    return hmacSha256(key, (QStringLiteral("AUTH|") + clientNonce + QLatin1Char('|')
                            + serverNonce).toUtf8());
}

QByteArray PairingCrypto::authOkProof(const QByteArray &key, const QString &clientNonce,
                                      const QString &serverNonce)
{
    return hmacSha256(key, (QStringLiteral("AUTH_OK|") + serverNonce + QLatin1Char('|')
                            + clientNonce).toUtf8());
}

QString PairingCrypto::hex(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

QByteArray PairingCrypto::unhex(const QString &text, bool *ok)
{
    const QByteArray bytes = QByteArray::fromHex(text.toLatin1());
    if (ok)
        *ok = (bytes.size() * 2 == text.size());
    return bytes;
}

} // namespace album::sync
