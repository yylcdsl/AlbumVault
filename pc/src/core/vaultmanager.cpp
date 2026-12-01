#include "vaultmanager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonValue>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QUuid>

namespace album {

namespace {
const char *kJsonName = "vault.json";
}

VaultManager::VaultManager(const QString &vaultDir, QObject *parent)
    : QObject(parent)
    , m_vaultDir(vaultDir)
{
}

QString VaultManager::dbPath() const
{
    return m_vaultDir + QStringLiteral("/album.db");
}

QString VaultManager::cacheDir() const
{
    return m_vaultDir + QStringLiteral("/.cache");
}

QString VaultManager::logDir() const
{
    return m_vaultDir + QStringLiteral("/logs");
}

QString VaultManager::thumbPath(const QString &blobName) const
{
    // blobName 唯一，直接用它的 uuid 前缀做缓存名，避免再引入一套 id 映射
    QString base = blobName;
    const int dot = base.indexOf(QLatin1Char('.'));
    if (dot > 0)
        base = base.left(dot);
    return cacheDir() + QStringLiteral("/") + base + QStringLiteral(".webp");
}

bool VaultManager::initialize(QString *error)
{
    QDir dir;
    if (!dir.mkpath(m_vaultDir) || !dir.mkpath(cacheDir()) || !dir.mkpath(logDir())) {
        if (error) *error = QStringLiteral("无法创建库目录：") + m_vaultDir;
        return false;
    }
    return loadJson(error);
}

bool VaultManager::loadJson(QString *error)
{
    const QString path = m_vaultDir + QLatin1Char('/') + QString::fromLatin1(kJsonName);
    QJsonObject obj;

    if (QFile::exists(path)) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            if (error) *error = QStringLiteral("读取 vault.json 失败");
            return false;
        }
        QJsonParseError pe{};
        obj = QJsonDocument::fromJson(f.readAll(), &pe).object();
        if (pe.error != QJsonParseError::NoError) {
            // 损坏的库描述文件不该直接覆盖，交给用户在设置里处理
            if (error) *error = QStringLiteral("vault.json 解析失败：") + pe.errorString();
            return false;
        }
    } else {
        obj.insert(QStringLiteral("version"), 1);
        obj.insert(QStringLiteral("libId"),
                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        obj.insert(QStringLiteral("createdAt"), QDateTime::currentMSecsSinceEpoch());
    }

    m_json = obj;
    m_libId = obj.value(QStringLiteral("libId")).toString();
    m_pwdSalt = QByteArray::fromHex(obj.value(QStringLiteral("pwdSalt")).toString().toLatin1());
    m_pwdHash = obj.value(QStringLiteral("pwdHash")).toString();
    m_iterations = obj.value(QStringLiteral("pwdIter")).toInt(10000);
    if (m_iterations <= 0)
        m_iterations = 10000;
    m_pwdLength = obj.value(QStringLiteral("pwdLen")).toInt(0);
    m_failedCount = obj.value(QStringLiteral("failedCount")).toInt(0);
    m_lockUntilMs = static_cast<qint64>(obj.value(QStringLiteral("lockUntil")).toDouble(0));
    m_lockMinutes = obj.value(QStringLiteral("lockMinutes")).toInt(5);
    if (m_lockMinutes < 0)
        m_lockMinutes = 0;
    m_privateRoot = obj.value(QStringLiteral("privateRoot")).toString();

    return saveJson(error);
}

bool VaultManager::saveJson(QString *error)
{
    m_json.insert(QStringLiteral("version"), 1);
    m_json.insert(QStringLiteral("libId"), m_libId);
    m_json.insert(QStringLiteral("pwdSalt"), QString::fromLatin1(m_pwdSalt.toHex()));
    m_json.insert(QStringLiteral("pwdHash"), m_pwdHash);
    m_json.insert(QStringLiteral("pwdIter"), m_iterations);
    m_json.insert(QStringLiteral("pwdLen"), m_pwdLength);
    m_json.insert(QStringLiteral("failedCount"), m_failedCount);
    m_json.insert(QStringLiteral("lockUntil"), static_cast<double>(m_lockUntilMs));
    m_json.insert(QStringLiteral("lockMinutes"), m_lockMinutes);
    m_json.insert(QStringLiteral("privateRoot"), m_privateRoot);

    const QString path = m_vaultDir + QLatin1Char('/') + QString::fromLatin1(kJsonName);
    QSaveFile f(path);   // 原子写，避免断电留下半个 json
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("写入 vault.json 失败");
        return false;
    }
    f.write(QJsonDocument(m_json).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}

QString VaultManager::hashPassword(const QString &password, const QByteArray &salt, int iterations)
{
    // PBKDF2-HMAC-SHA256；内容本来就没加密，这里只是让“口令”不像 Android 版那样明文躺在源码里
    const QByteArray key = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256, password.toUtf8(), salt, iterations, 32);
    return QString::fromLatin1(key.toHex());
}

bool VaultManager::setPassword(const QString &password, QString *error)
{
    if (password.isEmpty()) {
        if (error) *error = QStringLiteral("口令不能为空");
        return false;
    }
    m_pwdSalt = QByteArray(16, '\0');
    for (int i = 0; i < m_pwdSalt.size(); ++i)
        m_pwdSalt[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
    m_iterations = 10000;
    m_pwdHash = hashPassword(password, m_pwdSalt, m_iterations);
    m_pwdLength = password.length();
    m_failedCount = 0;
    m_lockUntilMs = 0;
    return saveJson(error);
}

bool VaultManager::changePassword(const QString &oldPwd, const QString &newPwd, QString *error)
{
    if (!verifyPassword(oldPwd)) {
        if (error) *error = QStringLiteral("原口令不正确");
        return false;
    }
    return setPassword(newPwd, error);
}

bool VaultManager::verifyPassword(const QString &password)
{
    if (!hasPassword())
        return false;

    if (lockoutSecondsLeft() > 0)
        return false;

    const QString candidate = hashPassword(password, m_pwdSalt, m_iterations);
    // 定长比较，避免时序差异（虽然此模型下价值有限，但成本为零）
    bool equal = candidate.size() == m_pwdHash.size();
    if (equal) {
        int diff = 0;
        for (int i = 0; i < candidate.size(); ++i)
            diff |= (candidate.at(i).unicode() ^ m_pwdHash.at(i).unicode());
        equal = diff == 0;
    }

    if (equal) {
        // 老配置里没记位数：这次成功解锁顺手补上，下次就能“输满自动验证”
        bool lenChanged = false;
        if (password.length() != m_pwdLength) {
            m_pwdLength = password.length();
            lenChanged = true;
        }
        if (m_failedCount != 0 || m_lockUntilMs != 0 || lenChanged) {
            m_failedCount = 0;
            m_lockUntilMs = 0;
            saveJson(nullptr);
        }
        return true;
    }

    ++m_failedCount;
    // 前 4 次不锁，第 5 次起指数退避，最多 30 分钟
    if (m_failedCount >= 5) {
        const int steps = qMin(m_failedCount - 5, 6);
        const qint64 seconds = qMin<qint64>(30LL * 60, 60LL << steps);
        m_lockUntilMs = QDateTime::currentMSecsSinceEpoch() + seconds * 1000;
    }
    saveJson(nullptr);
    return false;
}

int VaultManager::lockoutSecondsLeft() const
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lockUntilMs <= now)
        return 0;
    return static_cast<int>((m_lockUntilMs - now) / 1000 + 1);
}

void VaultManager::setLockMinutes(int minutes)
{
    m_lockMinutes = qMax(0, minutes);
    saveJson(nullptr);
}

void VaultManager::setPrivateRoot(const QString &path)
{
    m_privateRoot = path.trimmed().isEmpty() ? QString() : QDir(path).absolutePath();
    saveJson(nullptr);
}

} // namespace album
