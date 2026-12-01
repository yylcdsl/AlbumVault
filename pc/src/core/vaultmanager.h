#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>

namespace album {

// 库根管理：vault.json（版本/口令哈希/设置）+ 目录结构 + 缩略图缓存路径规则。
// 内容文件不在库目录里（导入只是就地改名），所以库里只有元数据与缓存。
class VaultManager : public QObject {
    Q_OBJECT
public:
    explicit VaultManager(const QString &vaultDir, QObject *parent = nullptr);

    bool initialize(QString *error);

    QString vaultDir() const { return m_vaultDir; }
    QString dbPath() const;
    QString cacheDir() const;
    QString logDir() const;
    QString thumbPath(const QString &blobName) const;

    bool hasPassword() const { return !m_pwdHash.isEmpty(); }
    /** 口令位数（只知道长度不知道内容），用于“输满就自动验证”；老配置没有记录时为 0 */
    int passwordLength() const { return m_pwdLength; }

    // 首次设置口令；成功后立即可用（不自动解锁，交给调用方决定）
    bool setPassword(const QString &password, QString *error = nullptr);
    // 校验口令，内部处理失败计数与锁定退避
    bool verifyPassword(const QString &password);

    int failedCount() const { return m_failedCount; }
    int lockoutSecondsLeft() const;   // 0 表示未锁定

    int lockMinutes() const { return m_lockMinutes; }
    void setLockMinutes(int minutes);

    // 私有内容根目录：图片/视频/文档/漫画 与固定 导出 子目录的父目录；空表示未配置
    QString privateRoot() const { return m_privateRoot; }
    void setPrivateRoot(const QString &path);

    // 修改口令（哈希重算，与文件无关，因为本来就没加密）
    bool changePassword(const QString &oldPwd, const QString &newPwd, QString *error = nullptr);

    QString libraryId() const { return m_libId; }

private:
    static QString hashPassword(const QString &password, const QByteArray &salt, int iterations);
    bool loadJson(QString *error);
    bool saveJson(QString *error);

    QString m_vaultDir;
    QByteArray m_pwdSalt;
    QString m_pwdHash;
    int m_iterations = 10000;
    int m_pwdLength = 0;
    int m_failedCount = 0;
    qint64 m_lockUntilMs = 0;
    int m_lockMinutes = 5;
    QString m_privateRoot;
    QString m_libId;
    QJsonObject m_json;
};

} // namespace album
