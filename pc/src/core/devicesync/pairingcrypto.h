#pragma once

#include <QByteArray>
#include <QString>

namespace album::sync {

// 配对与鉴权用到的密码学原语，实现必须与 Android 端 PairingCrypto.kt 完全一致。
class PairingCrypto {
public:
    static QByteArray sha256(const QByteArray &data);
    static QByteArray hmacSha256(const QByteArray &key, const QByteArray &data);

    // PBKDF2-HMAC-SHA256（Qt 自带实现）
    static QByteArray pbkdf2(const QByteArray &password, const QByteArray &salt,
                             int iterations, int keyLength);

    static bool constantTimeEquals(const QByteArray &a, const QByteArray &b);

    static QByteArray randomBytes(int size);
    static QString randomHex(int size);

    // 两端各自用 6 位码 + 排序后的 dev_id 派生，不在网络传输
    static QByteArray longTermKey(const QString &pairCode, const QString &devIdA,
                                  const QString &devIdB);

    static QByteArray pairProof(const QByteArray &key, const QString &clientNonce,
                                const QString &serverNonce);
    static QByteArray pairOkProof(const QByteArray &key, const QString &clientNonce,
                                  const QString &serverNonce);
    static QByteArray authProof(const QByteArray &key, const QString &clientNonce,
                                const QString &serverNonce);
    static QByteArray authOkProof(const QByteArray &key, const QString &clientNonce,
                                  const QString &serverNonce);

    static QString hex(const QByteArray &bytes);
    static QByteArray unhex(const QString &text, bool *ok = nullptr);
};

} // namespace album::sync
