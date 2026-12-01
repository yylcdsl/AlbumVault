#include "syncfolderdetector.h"

#include <QFileInfo>
#include <QSet>
#include <QStringList>

namespace album {

namespace {

struct ClientPattern {
    const char *name;
    QStringList keywords;   // 路径片段关键字（小写）
};

QVector<ClientPattern> patterns()
{
    return {
        { "OneDrive",   { QStringLiteral("onedrive") } },
        { "Dropbox",    { QStringLiteral("dropbox") } },
        { "坚果云",      { QStringLiteral("nutstore"),
                          QStringLiteral("坚果云"),
                          QStringLiteral("jianguoyun") } },
        { "Google Drive", { QStringLiteral("google drive"),
                            QStringLiteral("googledrive"),
                            QStringLiteral("drivefs") } },
        { "百度网盘",    { QStringLiteral("baidunetdisk"),
                          QStringLiteral("百度网盘") } },
        { "iCloud",     { QStringLiteral("icloud") } },
        { "腾讯微云",    { QStringLiteral("weiyun") } },
        { "阿里云盘",    { QStringLiteral("aliyundrive") } },
    };
}

} // namespace

QString SyncFolderDetector::clientForDir(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return QString();

    const QString lower = QFileInfo(dirPath).absoluteFilePath().toLower();

    // OneDrive 的实际目录可能被用户改名，环境变量更可靠
    const QString oneDriveEnv = qEnvironmentVariable("OneDrive");
    if (!oneDriveEnv.isEmpty() && lower.startsWith(QFileInfo(oneDriveEnv).absoluteFilePath().toLower()))
        return QStringLiteral("OneDrive");

    for (const ClientPattern &p : patterns()) {
        for (const QString &kw : p.keywords) {
            if (lower.contains(kw))
                return QString::fromUtf8(p.name);
        }
    }
    return QString();
}

QStringList SyncFolderDetector::detect(const QStringList &pathList)
{
    QStringList hits;
    QSet<QString> seen;
    for (const QString &p : pathList) {
        const QString client = clientForDir(p);
        if (client.isEmpty())
            continue;
        const QString key = client + QLatin1Char('|') + QFileInfo(p).absolutePath();
        if (!seen.contains(key)) {
            seen.insert(key);
            hits << QStringLiteral("%1（%2）").arg(QFileInfo(p).absolutePath(), client);
        }
    }
    return hits;
}

} // namespace album
