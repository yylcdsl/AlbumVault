#include "comiclibrary.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QPointer>
#include <QTcpSocket>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>
#include <QUrl>
#include <QtConcurrent>

#include <algorithm>
#include <functional>

#include <private/qzipwriter_p.h>

namespace album {

namespace {

const char *kComicIndexSuffix = ".comicindex.private";
const char *kChapterIndexSuffix = ".chapterindex.private";
const int kComicWebPort = 8765;

struct ImportChapter {
    int number = 0;
    QString name;
    QString label;
    QString sourceDir;
    QStringList pages;
};

struct ImportComic {
    QString title;
    QString subtitle;
    QString coverPath;
    QString sourceDir;
    QString sourceVersion;
    QVector<ImportChapter> chapters;
};

struct ChapterIndexStats {
    int chapters = 0;
    int pages = 0;
    QString version;
};

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// 恢复（解密导出）时用作目录/文件名：去掉 Windows 非法字符，限制长度
QString safeRestoreName(const QString &name)
{
    QString out = name.trimmed();
    if (out.isEmpty())
        return QStringLiteral("未命名");
    out.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]")),
                QStringLiteral("_"));
    out = out.simplified();
    if (out.size() > 80)
        out = out.left(80).trimmed();
    if (out.isEmpty())
        return QStringLiteral("未命名");
    return out;
}

// 库里页面的扩展名被替换成 .private，还原时按内容判断真实格式
QString restoreSuffix(const QString &path)
{
    const QMimeType type = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
    QString suffix = type.preferredSuffix();
    if (suffix.isEmpty())
        suffix = QFileInfo(path).suffix();
    if (suffix.isEmpty())
        suffix = QStringLiteral("jpg");
    return suffix;
}

bool isImageName(const QString &name)
{
    const QString suffix = QFileInfo(name).suffix().toLower();
    return suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg")
           || suffix == QStringLiteral("png") || suffix == QStringLiteral("webp")
           || suffix == QStringLiteral("gif") || suffix == QStringLiteral("bmp");
}

bool naturalLess(const QString &a, const QString &b)
{
    int i = 0;
    int j = 0;
    while (i < a.size() && j < b.size()) {
        if (a.at(i).isDigit() && b.at(j).isDigit()) {
            const int si = i;
            const int sj = j;
            while (i < a.size() && a.at(i).isDigit())
                ++i;
            while (j < b.size() && b.at(j).isDigit())
                ++j;
            const QString na = a.mid(si, i - si);
            const QString nb = b.mid(sj, j - sj);
            bool okA = false;
            bool okB = false;
            const qlonglong va = na.toLongLong(&okA);
            const qlonglong vb = nb.toLongLong(&okB);
            if (okA && okB && va != vb)
                return va < vb;
            if (na.size() != nb.size())
                return na.size() < nb.size();
        } else {
            const QChar ca = a.at(i).toLower();
            const QChar cb = b.at(j).toLower();
            if (ca != cb)
                return ca < cb;
            ++i;
            ++j;
        }
    }
    return a.size() < b.size();
}

QStringList imageFilesInDir(const QString &dirPath, bool skipCover = false)
{
    QDir dir(dirPath);
    const QFileInfoList infos = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::NoSort);
    QStringList names;
    for (const QFileInfo &info : infos) {
        if (!isImageName(info.fileName()))
            continue;
        if (skipCover && info.fileName().startsWith(QStringLiteral("cover."), Qt::CaseInsensitive))
            continue;
        names << info.fileName();
    }
    std::sort(names.begin(), names.end(), naturalLess);
    QStringList paths;
    paths.reserve(names.size());
    for (const QString &name : names)
        paths << dir.filePath(name);
    return paths;
}

// 普通漫画目录里约定的封面文件：根目录下 cover.jpg/png/webp 等
QString coverFileInDir(const QString &dirPath)
{
    QDir dir(dirPath);
    const QFileInfoList infos = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::NoSort);
    for (const QFileInfo &info : infos) {
        if (info.fileName().startsWith(QStringLiteral("cover."), Qt::CaseInsensitive)
            && isImageName(info.fileName()))
            return info.absoluteFilePath();
    }
    return QString();
}

void chapterInfoFromName(const QString &folderName, int fallbackNumber,
                         int *number, QString *name, QString *label)
{
    const QRegularExpression digitRe(QStringLiteral("(\\d+)"));
    const QRegularExpressionMatch match = digitRe.match(folderName);
    if (!match.hasMatch()) {
        *number = fallbackNumber;
        *name = folderName;
        *label = QStringLiteral("第%1章").arg(fallbackNumber);
        return;
    }

    *number = match.captured(1).toInt();
    QString rest = folderName.mid(match.capturedEnd(1)).trimmed();
    if (rest.startsWith(QStringLiteral("章")) || rest.startsWith(QStringLiteral("话"))
        || rest.startsWith(QStringLiteral("集"))) {
        rest = rest.mid(1).trimmed();
    }
    rest.remove(QRegularExpression(QStringLiteral("^[\\s._\\-—:：]+")));
    *name = rest;

    const QRegularExpression labelRe(QStringLiteral("第\\s*\\d+\\s*[章话集]"));
    const QRegularExpressionMatch labelMatch = labelRe.match(folderName);
    *label = labelMatch.hasMatch() ? labelMatch.captured(0)
                                   : QStringLiteral("第%1章").arg(*number);
}

bool parseChapterIndexFile(const QString &indexPath, const QString &comicDir,
                           QVector<ImportChapter> *chapters, QString *error)
{
    QFile file(indexPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取章节索引");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("章节索引不是合法 JSON");
        return false;
    }

    const QString comicPath = QDir(comicDir).absolutePath();
    const QJsonArray array = doc.object().value(QStringLiteral("chapters")).toArray();
    int fallback = 1;
    for (const QJsonValue &value : array) {
        const QJsonObject obj = value.toObject();
        const QString dirName = obj.value(QStringLiteral("dir")).toString().trimmed();
        if (dirName.isEmpty() || dirName.contains(QLatin1Char('/'))
            || dirName.contains(QLatin1Char('\\')) || dirName == QStringLiteral(".."))
            continue;

        ImportChapter chapter;
        chapter.number = obj.value(QStringLiteral("number")).toInt();
        chapter.name = obj.value(QStringLiteral("name")).toString().trimmed();
        chapter.label = obj.value(QStringLiteral("label")).toString().trimmed();
        chapter.sourceDir = QDir(comicPath).filePath(dirName);

        const QJsonArray pages = obj.value(QStringLiteral("pages")).toArray();
        for (const QJsonValue &pageValue : pages) {
            const QString page = pageValue.toString().trimmed();
            if (page.isEmpty() || page.contains(QLatin1Char('/'))
                || page.contains(QLatin1Char('\\')) || page == QStringLiteral(".."))
                continue;
            const QString path = QDir(chapter.sourceDir).filePath(page);
            if (QFileInfo::exists(path))
                chapter.pages << path;
        }
        if (chapter.pages.isEmpty())
            chapter.pages = imageFilesInDir(chapter.sourceDir);
        if (chapter.pages.isEmpty())
            continue;

        if (chapter.number <= 0)
            chapter.number = fallback;
        if (chapter.label.isEmpty())
            chapter.label = QStringLiteral("第%1章").arg(chapter.number);
        if (chapter.name.isEmpty())
            chapter.name = QFileInfo(chapter.sourceDir).fileName();
        chapters->append(chapter);
        ++fallback;
    }
    return !chapters->isEmpty();
}

bool readJsonObject(const QString &path, QJsonObject *out, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取 JSON");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("JSON 格式错误");
        return false;
    }
    *out = doc.object();
    return true;
}

bool writeJsonObject(const QString &path, const QJsonObject &obj, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("无法写入 JSON");
        return false;
    }
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("保存 JSON 失败");
        return false;
    }
    return true;
}

// 只统计章节/页数并算出索引内容指纹；用于判断源漫画是否比已导入版本更新。
bool readChapterIndexStats(const QString &path, ChapterIndexStats *stats, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取章节索引");
        return false;
    }
    const QByteArray bytes = file.readAll();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("章节索引不是合法 JSON");
        return false;
    }

    stats->version =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const QJsonArray chapters = doc.object().value(QStringLiteral("chapters")).toArray();
    for (const QJsonValue &value : chapters) {
        const QJsonArray pages = value.toObject().value(QStringLiteral("pages")).toArray();
        if (pages.isEmpty())
            continue;
        ++stats->chapters;
        stats->pages += pages.size();
    }
    return stats->chapters > 0;
}

// 识别三种来源：带总索引的库目录、单部加密漫画目录、普通章节文件夹
bool scanComicSource(const QString &sourcePath, ImportComic *out, QString *error)
{
    const QFileInfo sourceInfo(sourcePath);
    if (!sourceInfo.isDir()) {
        if (error)
            *error = QStringLiteral("请选择漫画目录");
        return false;
    }
    QDir sourceDir(sourcePath);

    const QFileInfoList rootIndexes = sourceDir.entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    if (!rootIndexes.isEmpty()) {
        QJsonObject root;
        if (!readJsonObject(rootIndexes.first().absoluteFilePath(), &root, error))
            return false;
        const QJsonArray comics = root.value(QStringLiteral("comics")).toArray();
        if (comics.size() != 1) {
            if (error)
                *error = QStringLiteral("请选择单部漫画目录");
            return false;
        }
        const QJsonObject entry = comics.first().toObject();
        out->title = entry.value(QStringLiteral("title")).toString().trimmed();
        out->subtitle = entry.value(QStringLiteral("subtitle")).toString().trimmed();
        const QString dirName = entry.value(QStringLiteral("dir")).toString().trimmed();
        if (dirName.isEmpty() || dirName.contains(QLatin1Char('/'))
            || dirName.contains(QLatin1Char('\\'))) {
            if (error)
                *error = QStringLiteral("漫画目录字段无效");
            return false;
        }
        const QString comicDir = QDir(sourcePath).filePath(dirName);
        QString chapterIndex;
        const QString chaptersFile = entry.value(QStringLiteral("chapters")).toString().trimmed();
        if (!chaptersFile.isEmpty())
            chapterIndex = QDir(comicDir).filePath(chaptersFile);
        else {
            const QFileInfoList list = QDir(comicDir).entryInfoList(
                QStringList() << QStringLiteral("*%1").arg(QLatin1String(kChapterIndexSuffix)),
                QDir::Files | QDir::Readable, QDir::Time);
            if (!list.isEmpty())
                chapterIndex = list.first().absoluteFilePath();
        }
        if (chapterIndex.isEmpty()
            || !parseChapterIndexFile(chapterIndex, comicDir, &out->chapters, error))
            return false;

        const QString cover = entry.value(QStringLiteral("cover")).toString().trimmed();
        if (!cover.isEmpty())
            out->coverPath = QDir(comicDir).filePath(cover);
        if (out->coverPath.isEmpty() || !QFileInfo::exists(out->coverPath))
            out->coverPath = out->chapters.first().pages.first();
        if (out->title.isEmpty())
            out->title = QFileInfo(comicDir).fileName();
        return true;
    }

    // 单部漫画目录：优先从父目录总索引拿标题/副标题
    QString parentTitle;
    QString parentSubtitle;
    QString parentCover;
    QDir parentDir = sourceDir;
    if (parentDir.cdUp()) {
        const QFileInfoList parentRoots = parentDir.entryInfoList(
            QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
            QDir::Files | QDir::Readable, QDir::Time);
        if (!parentRoots.isEmpty()) {
            QJsonObject root;
            if (readJsonObject(parentRoots.first().absoluteFilePath(), &root, nullptr)) {
                const QJsonArray comics = root.value(QStringLiteral("comics")).toArray();
                for (const QJsonValue &value : comics) {
                    const QJsonObject entry = value.toObject();
                    if (entry.value(QStringLiteral("dir")).toString() == sourceDir.dirName()) {
                        parentTitle = entry.value(QStringLiteral("title")).toString().trimmed();
                        parentSubtitle =
                            entry.value(QStringLiteral("subtitle")).toString().trimmed();
                        parentCover = entry.value(QStringLiteral("cover")).toString().trimmed();
                        break;
                    }
                }
            }
        }
    }

    const QFileInfoList chapterIndexes = sourceDir.entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kChapterIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    if (!chapterIndexes.isEmpty()) {
        if (!parseChapterIndexFile(chapterIndexes.first().absoluteFilePath(), sourcePath,
                                   &out->chapters, error))
            return false;
        out->title = parentTitle.isEmpty() ? sourceDir.dirName() : parentTitle;
        out->subtitle = parentSubtitle;
        if (!parentCover.isEmpty())
            out->coverPath = QDir(sourcePath).filePath(parentCover);
        if (out->coverPath.isEmpty())
            out->coverPath = coverFileInDir(sourcePath);
        if (out->coverPath.isEmpty() || !QFileInfo::exists(out->coverPath))
            out->coverPath = out->chapters.first().pages.first();
        return true;
    }

    // 普通目录：每个子目录一章；如果没有子目录，就把当前目录当单章
    QVector<ImportChapter> chapters;
    const QFileInfoList subdirs =
        sourceDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subdirs) {
        const QStringList pages = imageFilesInDir(sub.absoluteFilePath());
        if (pages.isEmpty())
            continue;
        ImportChapter chapter;
        chapter.sourceDir = sub.absoluteFilePath();
        chapterInfoFromName(sub.fileName(), chapters.size() + 1, &chapter.number,
                            &chapter.name, &chapter.label);
        chapter.pages = pages;
        chapters << chapter;
    }
    if (chapters.isEmpty()) {
        const QStringList pages = imageFilesInDir(sourcePath, true);
        if (!pages.isEmpty()) {
            ImportChapter chapter;
            chapter.sourceDir = sourcePath;
            chapter.pages = pages;
            chapterInfoFromName(sourceDir.dirName(), 1, &chapter.number, &chapter.name,
                                &chapter.label);
            chapters << chapter;
        }
    }
    if (chapters.isEmpty()) {
        if (error)
            *error = QStringLiteral("没有找到章节图片");
        return false;
    }

    std::sort(chapters.begin(), chapters.end(),
              [](const ImportChapter &a, const ImportChapter &b) {
                  if (a.number != b.number)
                      return a.number < b.number;
                  return naturalLess(a.name, b.name);
              });
    for (int i = 0; i < chapters.size(); ++i) {
        if (chapters[i].number <= 0)
            chapters[i].number = i + 1;
    }

    out->chapters = chapters;
    out->title = parentTitle.isEmpty() ? sourceDir.dirName() : parentTitle;
    out->subtitle = parentSubtitle;
    if (!parentCover.isEmpty())
        out->coverPath = QDir(sourcePath).filePath(parentCover);
    if (out->coverPath.isEmpty())
        out->coverPath = coverFileInDir(sourcePath);
    if (out->coverPath.isEmpty() || !QFileInfo::exists(out->coverPath))
        out->coverPath = out->chapters.first().pages.first();
    return true;
}

bool importComicData(const QString &destRoot, const ImportComic &data, QString *error,
                     const std::function<void(const QString &)> &progress,
                     const QString &replaceDir)
{
    QDir().mkpath(destRoot);
    const QString comicUuid = newUuid();
    const QString comicDir = QDir(destRoot).filePath(comicUuid);
    if (!QDir().mkpath(comicDir)) {
        if (error)
            *error = QStringLiteral("无法创建漫画目录");
        return false;
    }

    auto cleanup = [&comicDir]() { QDir(comicDir).removeRecursively(); };
    QJsonArray chapterArray;
    QString firstPageSource;
    int totalPages = 0;

    for (const ImportChapter &chapter : data.chapters) {
        const QString chapterUuid = newUuid();
        const QString chapterDir = QDir(comicDir).filePath(chapterUuid);
        if (!QDir().mkpath(chapterDir)) {
            cleanup();
            if (error)
                *error = QStringLiteral("无法创建章节目录");
            return false;
        }

        QJsonArray pages;
        for (const QString &page : chapter.pages) {
            if (!QFileInfo::exists(page))
                continue;
            if (firstPageSource.isEmpty())
                firstPageSource = page;
            const QString pageName = newUuid() + QStringLiteral(".image.private");
            const QString target = QDir(chapterDir).filePath(pageName);
            if (!QFile::copy(page, target)) {
                cleanup();
                if (error)
                    *error = QStringLiteral("复制图片失败：") + QFileInfo(page).fileName();
                return false;
            }
            pages << pageName;
            ++totalPages;
            if (progress && totalPages % 20 == 0)
                progress(QStringLiteral("正在复制：%1 页").arg(totalPages));
        }
        if (pages.isEmpty())
            continue;

        QJsonObject obj;
        obj.insert(QStringLiteral("number"), chapter.number);
        obj.insert(QStringLiteral("name"), chapter.name);
        obj.insert(QStringLiteral("label"), chapter.label);
        obj.insert(QStringLiteral("dir"), chapterUuid);
        obj.insert(QStringLiteral("pages"), pages);
        chapterArray << obj;
    }

    if (chapterArray.isEmpty() || firstPageSource.isEmpty()) {
        cleanup();
        if (error)
            *error = QStringLiteral("没有可导入的图片");
        return false;
    }

    QString coverName;
    const QString coverSource =
        (!data.coverPath.isEmpty() && QFileInfo::exists(data.coverPath)) ? data.coverPath
                                                                        : firstPageSource;
    if (!coverSource.isEmpty()) {
        coverName = newUuid() + QStringLiteral(".image.private");
        if (!QFile::copy(coverSource, QDir(comicDir).filePath(coverName))) {
            cleanup();
            if (error)
                *error = QStringLiteral("复制封面失败");
            return false;
        }
    }

    const QString chapterIndexName = newUuid() + QStringLiteral(".chapterindex.private");
    QJsonObject chapterDoc;
    chapterDoc.insert(QStringLiteral("version"), 1);
    chapterDoc.insert(QStringLiteral("chapters"), chapterArray);
    if (!writeJsonObject(QDir(comicDir).filePath(chapterIndexName), chapterDoc, error)) {
        cleanup();
        return false;
    }

    // 合并到漫画根目录的总索引；更新时优先找到包含旧漫画条目的那个索引
    const QFileInfoList roots = QDir(destRoot).entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    QString rootPath;
    QJsonObject root;
    if (!replaceDir.isEmpty()) {
        for (const QFileInfo &info : roots) {
            QJsonObject candidate;
            if (!readJsonObject(info.absoluteFilePath(), &candidate, nullptr))
                continue;
            const QJsonArray comics = candidate.value(QStringLiteral("comics")).toArray();
            bool found = false;
            for (const QJsonValue &value : comics) {
                if (value.toObject().value(QStringLiteral("dir")).toString() == replaceDir) {
                    found = true;
                    break;
                }
            }
            if (found) {
                rootPath = info.absoluteFilePath();
                root = candidate;
                break;
            }
        }
    }
    if (rootPath.isEmpty() && !roots.isEmpty()) {
        rootPath = roots.first().absoluteFilePath();
        if (!readJsonObject(rootPath, &root, error)) {
            cleanup();
            return false;
        }
    }
    if (rootPath.isEmpty())
        rootPath = QDir(destRoot).filePath(newUuid() + QStringLiteral(".comicindex.private"));

    QJsonArray comics = root.value(QStringLiteral("comics")).toArray();
    QJsonObject entry;
    entry.insert(QStringLiteral("title"),
                 data.title.isEmpty() ? QStringLiteral("未命名漫画") : data.title);
    if (!data.subtitle.isEmpty())
        entry.insert(QStringLiteral("subtitle"), data.subtitle);
    entry.insert(QStringLiteral("dir"), comicUuid);
    if (!coverName.isEmpty())
        entry.insert(QStringLiteral("cover"), coverName);
    entry.insert(QStringLiteral("chapters"), chapterIndexName);
    if (!data.sourceDir.isEmpty())
        entry.insert(QStringLiteral("sourceDir"), data.sourceDir);
    if (!data.sourceVersion.isEmpty())
        entry.insert(QStringLiteral("sourceVersion"), data.sourceVersion);

    if (replaceDir.isEmpty()) {
        comics << entry;
    } else {
        QJsonArray updated;
        bool replaced = false;
        for (const QJsonValue &value : comics) {
            const QJsonObject old = value.toObject();
            if (old.value(QStringLiteral("dir")).toString() == replaceDir) {
                updated << entry;
                replaced = true;
            } else {
                updated << value;
            }
        }
        if (!replaced)
            updated << entry;
        comics = updated;
    }

    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("comics"), comics);
    if (!writeJsonObject(rootPath, root, error)) {
        cleanup();
        return false;
    }

    if (progress)
        progress(QStringLiteral("正在写入索引…"));
    return true;
}

} // namespace

ComicLibrary::ComicLibrary(const QString &appDataRoot, QObject *parent)
    : QObject(parent), m_appDataRoot(appDataRoot)
{
    loadSettings();
    m_importSourcePath = resolveImportSourcePath();
    if (!m_rootPath.isEmpty())
        refresh();
}

void ComicLibrary::loadSettings()
{
    QSettings settings;
    m_showHiddenComics = settings.value(QStringLiteral("comic/showHiddenComics"), false).toBool();
    m_showHiddenChapters = settings.value(QStringLiteral("comic/showHiddenChapters"), false).toBool();
    m_showHiddenPages = settings.value(QStringLiteral("comic/showHiddenPages"), false).toBool();
    m_hidden.clear();
    const QStringList hidden = settings.value(QStringLiteral("comic/hidden")).toStringList();
    for (const QString &key : hidden)
        m_hidden.insert(key);
    m_pinOrder = settings.value(QStringLiteral("comic/pinOrder")).toStringList();
}

void ComicLibrary::saveHidden()
{
    QStringList list;
    list.reserve(m_hidden.size());
    for (const QString &key : m_hidden)
        list << key;
    QSettings settings;
    settings.setValue(QStringLiteral("comic/hidden"), list);
}

void ComicLibrary::setRootPath(const QString &path)
{
    const QString normalized = path.trimmed().isEmpty() ? QString()
                                                        : QDir(path).absolutePath();
    if (normalized == m_rootPath) {
        refresh();
        return;
    }
    // 切换根目录时不沿用上一次的漫画/章节选择
    m_currentComic = -1;
    m_currentChapter = -1;
    m_rootPath = normalized;
    emit rootPathChanged();
    refresh();
}

void ComicLibrary::setExportPath(const QString &path)
{
    const QString normalized = path.trimmed().isEmpty() ? QString()
                                                        : QDir(path).absolutePath();
    if (normalized == m_exportPath)
        return;
    m_exportPath = normalized;
    if (!m_exportPath.isEmpty())
        QDir().mkpath(m_exportPath);
}

QString ComicLibrary::resolveImportSourcePath() const
{
    // 测试或外部调用显式指定后，不再跟随下载工具配置
    if (m_importSourceManual && !m_importSourcePath.trimmed().isEmpty())
        return QDir::cleanPath(QDir(m_importSourcePath).absolutePath());

    // 环境变量作为最高优先级的临时覆盖
    const QString env = qEnvironmentVariable("ALBUM_COMIC_LIBRARY").trimmed();
    if (!env.isEmpty())
        return QDir::cleanPath(QDir(env).absolutePath());

    // 下载工具（comic-tools/comic_web.py）把目录保存在 comic_web_settings.json 的 save_dir；
    // 每次刷新都重新读取，下载工具改了目录后点“刷新”即可同步。
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList settingsFiles;
    const QString settingsEnv = qEnvironmentVariable("ALBUM_COMIC_SETTINGS").trimmed();
    if (!settingsEnv.isEmpty())
        settingsFiles << settingsEnv;
    settingsFiles << QDir(appDir).filePath(QStringLiteral("comic-tools/comic_web_settings.json"))
                  << QDir(appDir).filePath(QStringLiteral("../comic-tools/comic_web_settings.json"))
                  << QDir(appDir).filePath(
                         QStringLiteral("../../comic-tools/comic_web_settings.json"))
                  << QDir(QDir::currentPath())
                         .filePath(QStringLiteral("comic-tools/comic_web_settings.json"));
    for (const QString &settingsFile : settingsFiles) {
        QJsonObject settings;
        if (!readJsonObject(settingsFile, &settings, nullptr))
            continue;
        const QString saveDir = settings.value(QStringLiteral("save_dir")).toString().trimmed();
        if (saveDir.isEmpty())
            continue;
        const QString configured =
            QDir::isAbsolutePath(saveDir)
                ? saveDir
                : QDir(QFileInfo(settingsFile).absolutePath()).filePath(saveDir);
        return QDir::cleanPath(QDir(configured).absolutePath());
    }

    QStringList candidates;
    candidates << QDir(appDir).filePath(QStringLiteral("comic-library/comic"))
               << QDir(appDir).filePath(QStringLiteral("../comic-library/comic"))
               << QDir(appDir).filePath(QStringLiteral("../../comic-library/comic"))
               << QDir(QDir::currentPath()).filePath(QStringLiteral("comic-library/comic"));

    for (const QString &candidate : candidates) {
        const QString clean = QDir::cleanPath(QDir(candidate).absolutePath());
        if (QFileInfo(clean).isDir())
            return clean;
    }
    return QDir::cleanPath(QDir(candidates.first()).absolutePath());
}

void ComicLibrary::setImportSourcePath(const QString &path)
{
    const QString normalized = path.trimmed().isEmpty()
        ? QString()
        : QDir::cleanPath(QDir(path).absolutePath());
    const bool manual = !normalized.isEmpty();
    if (normalized == m_importSourcePath && manual == m_importSourceManual)
        return;
    m_importSourcePath = normalized;
    m_importSourceManual = manual;
    emit importSourcePathChanged();
    refreshImportCandidates();
}

QString ComicLibrary::resolveComicToolsPath() const
{
    const auto usable = [](const QString &path) {
        const QDir dir(path);
        return dir.exists() && QFileInfo(dir.filePath(QStringLiteral("comic_web.py"))).isFile()
            && QFileInfo(dir.filePath(QStringLiteral("comic_web.html"))).isFile();
    };

    QStringList candidates;
    const QString fromEnv = qEnvironmentVariable("ALBUM_COMIC_TOOLS").trimmed();
    if (!fromEnv.isEmpty())
        candidates << fromEnv;

    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << QDir(appDir).filePath(QStringLiteral("comic-tools"))
               << QDir(appDir).filePath(QStringLiteral("../comic-tools"))
               << QDir(appDir).filePath(QStringLiteral("../../comic-tools"))
               << QDir(QDir::currentPath()).filePath(QStringLiteral("comic-tools"));

    // 下载目录通常在 <项目>/comic-library/comic，往上两级就是 comic-tools
    if (!m_importSourcePath.trimmed().isEmpty()) {
        candidates << QDir(m_importSourcePath)
                          .absoluteFilePath(QStringLiteral("../../comic-tools"));
    }
    for (const QString &candidate : candidates) {
        const QString clean = QDir::cleanPath(QDir(candidate).absolutePath());
        if (usable(clean))
            return clean;
    }
    return {};
}

bool ComicLibrary::isComicWebPortOpen() const
{
    QTcpSocket socket;
    socket.connectToHost(QStringLiteral("127.0.0.1"), kComicWebPort);
    return socket.waitForConnected(150);
}

void ComicLibrary::setComicWebStatus(const QString &text)
{
    if (m_comicWebStatus == text)
        return;
    m_comicWebStatus = text;
    emit comicWebStatusChanged();
}

void ComicLibrary::startComicDownloadService()
{
    const QUrl pageUrl(QStringLiteral("http://127.0.0.1:%1/").arg(kComicWebPort));

    // 服务已经跑起来时直接打开页面，不重复启动
    if (isComicWebPortOpen()) {
        const bool opened = QDesktopServices::openUrl(pageUrl);
        setComicWebStatus(opened
                              ? QStringLiteral("漫画下载页面已打开")
                              : QStringLiteral("下载服务已在运行：http://127.0.0.1:%1")
                                    .arg(kComicWebPort));
        return;
    }

    const QString toolsDir = resolveComicToolsPath();
    const QString launcher =
        toolsDir.isEmpty()
            ? QString()
            : QDir(toolsDir).filePath(QStringLiteral("start_comic_web.bat"));
    if (launcher.isEmpty() || !QFileInfo(launcher).isFile()) {
        const QString message = QStringLiteral("未找到 comic-tools/start_comic_web.bat");
        setComicWebStatus(message);
        setNotice(message);
        return;
    }

    // 启动现成的下载服务脚本；脚本会在服务起来后自动打开下载页面
    const bool launched = QDesktopServices::openUrl(QUrl::fromLocalFile(launcher));
    if (!launched) {
        const QString message = QStringLiteral("无法启动 comic-tools/start_comic_web.bat");
        setComicWebStatus(message);
        setNotice(message);
        return;
    }
    setComicWebStatus(QStringLiteral("已启动漫画下载服务，下载页面会自动打开"));
}

void ComicLibrary::setImportSummary(const QString &text)
{
    if (m_importSummary == text)
        return;
    m_importSummary = text;
    emit importSummaryChanged();
}

void ComicLibrary::refreshImportCandidates()
{
    m_importCandidates.clear();
    m_importCandidateData.clear();

    const QString sourceRoot = resolveImportSourcePath();
    if (sourceRoot != m_importSourcePath) {
        m_importSourcePath = sourceRoot;
        emit importSourcePathChanged();
    }
    const QFileInfo sourceInfo(sourceRoot);
    if (sourceRoot.isEmpty() || !sourceInfo.isDir()) {
        setImportSummary(sourceRoot.isEmpty() ? QStringLiteral("未找到 comic-library/comic")
                                               : QStringLiteral("漫画库不存在：%1").arg(sourceRoot));
        emit importCandidatesChanged();
        return;
    }

    QDir rootDir(sourceRoot);
    const QFileInfoList indexFiles = rootDir.entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    if (indexFiles.isEmpty()) {
        setImportSummary(QStringLiteral("漫画库里没有总索引：%1").arg(sourceRoot));
        emit importCandidatesChanged();
        return;
    }

    QSet<QString> seenDirs;
    for (const QFileInfo &indexInfo : indexFiles) {
        QJsonObject root;
        if (!readJsonObject(indexInfo.absoluteFilePath(), &root, nullptr))
            continue;
        const QJsonArray comics = root.value(QStringLiteral("comics")).toArray();
        for (const QJsonValue &value : comics) {
            const QJsonObject obj = value.toObject();
            const QString sourceDir = obj.value(QStringLiteral("dir")).toString().trimmed();
            if (!isSafeSegment(sourceDir) || seenDirs.contains(sourceDir))
                continue;
            const QString comicPath = rootDir.filePath(sourceDir);
            if (!QFileInfo(comicPath).isDir())
                continue;

            QString chapterIndex = obj.value(QStringLiteral("chapters")).toString().trimmed();
            if (chapterIndex.isEmpty() || !isSafeSegment(chapterIndex)
                || !QFileInfo::exists(QDir(comicPath).filePath(chapterIndex))) {
                const QFileInfoList chapters = QDir(comicPath).entryInfoList(
                    QStringList() << QStringLiteral("*%1").arg(QLatin1String(kChapterIndexSuffix)),
                    QDir::Files | QDir::Readable, QDir::Time);
                chapterIndex = chapters.isEmpty() ? QString() : chapters.first().fileName();
            }
            if (chapterIndex.isEmpty())
                continue;

            ChapterIndexStats stats;
            if (!readChapterIndexStats(QDir(comicPath).filePath(chapterIndex), &stats, nullptr))
                continue;

            ImportCandidateData data;
            data.title = obj.value(QStringLiteral("title")).toString().trimmed();
            if (data.title.isEmpty())
                data.title = sourceDir;
            data.subtitle = obj.value(QStringLiteral("subtitle")).toString().trimmed();
            data.sourceDir = sourceDir;
            data.chapterIndex = chapterIndex;
            data.cover = obj.value(QStringLiteral("cover")).toString().trimmed();
            data.sourceVersion = stats.version;
            data.chapterCount = stats.chapters;
            data.pageCount = stats.pages;
            seenDirs.insert(sourceDir);
            m_importCandidateData << data;
        }
    }

    if (m_importCandidateData.isEmpty()) {
        setImportSummary(QStringLiteral("漫画库里没有可用的漫画"));
        emit importCandidatesChanged();
        return;
    }

    QHash<QString, int> sourceTitleCount;
    for (const ImportCandidateData &candidate : m_importCandidateData)
        ++sourceTitleCount[candidate.title];

    QHash<QString, int> destinationBySource;
    QHash<QString, QVector<int>> destinationByTitle;
    for (int i = 0; i < m_comicData.size(); ++i) {
        const ComicData &comic = m_comicData.at(i);
        if (!comic.sourceDir.isEmpty())
            destinationBySource.insert(comic.sourceDir, i);
        destinationByTitle[comic.title].append(i);
    }

    int importedCount = 0;
    int updateCount = 0;
    int newCount = 0;
    for (int i = 0; i < m_importCandidateData.size(); ++i) {
        ImportCandidateData &candidate = m_importCandidateData[i];
        int matched = -1;
        const auto exact = destinationBySource.constFind(candidate.sourceDir);
        if (exact != destinationBySource.constEnd())
            matched = exact.value();
        else if (sourceTitleCount.value(candidate.title) == 1
                 && destinationByTitle.value(candidate.title).size() == 1)
            matched = destinationByTitle.value(candidate.title).first();

        if (matched >= 0) {
            const ComicData &comic = m_comicData.at(matched);
            candidate.imported = true;
            candidate.targetDir = comic.dir;
            if (!comic.sourceVersion.isEmpty()) {
                candidate.needsUpdate = comic.sourceVersion != candidate.sourceVersion;
            } else {
                int destPages = 0;
                for (const ChapterData &chapter : comic.chapters)
                    destPages += chapter.pages.size();
                candidate.needsUpdate = candidate.chapterCount != comic.chapters.size()
                                        || candidate.pageCount != destPages;
            }
        }

        if (!candidate.imported)
            ++newCount;
        else if (candidate.needsUpdate)
            ++updateCount;
        else
            ++importedCount;

        QVariantMap item;
        item.insert(QStringLiteral("index"), i);
        item.insert(QStringLiteral("title"), candidate.title);
        item.insert(QStringLiteral("subtitle"), candidate.subtitle);
        item.insert(QStringLiteral("dir"), candidate.sourceDir);
        item.insert(QStringLiteral("chapterCount"), candidate.chapterCount);
        item.insert(QStringLiteral("pageCount"), candidate.pageCount);
        item.insert(QStringLiteral("detail"),
                    QStringLiteral("%1 章 · %2 页").arg(candidate.chapterCount)
                        .arg(candidate.pageCount));
        item.insert(QStringLiteral("imported"), candidate.imported);
        item.insert(QStringLiteral("needsUpdate"), candidate.needsUpdate);
        item.insert(QStringLiteral("targetDir"), candidate.targetDir);
        if (!candidate.imported) {
            item.insert(QStringLiteral("statusText"), QStringLiteral("未导入"));
            item.insert(QStringLiteral("actionText"), QStringLiteral("导入"));
            item.insert(QStringLiteral("actionKind"), QStringLiteral("import"));
        } else if (candidate.needsUpdate) {
            item.insert(QStringLiteral("statusText"), QStringLiteral("有更新"));
            item.insert(QStringLiteral("actionText"), QStringLiteral("更新"));
            item.insert(QStringLiteral("actionKind"), QStringLiteral("update"));
        } else {
            item.insert(QStringLiteral("statusText"), QStringLiteral("已导入"));
            item.insert(QStringLiteral("actionText"), QString());
            item.insert(QStringLiteral("actionKind"), QStringLiteral("none"));
        }
        m_importCandidates << item;
    }

    setImportSummary(QStringLiteral("共 %1 部 · 未导入 %2 · 可更新 %3 · 已导入 %4")
                         .arg(m_importCandidateData.size())
                         .arg(newCount)
                         .arg(updateCount)
                         .arg(importedCount));
    emit importCandidatesChanged();
}

void ComicLibrary::importComic(const QUrl &dir)
{
    if (m_importing)
        return;
    if (m_rootPath.isEmpty()) {
        setNotice(QStringLiteral("请先在设置里配置私有根目录"));
        return;
    }

    QString source = dir.isLocalFile() ? dir.toLocalFile() : dir.toString();
    source = source.trimmed();
    if (source.isEmpty() || !QFileInfo(source).isDir()) {
        setNotice(QStringLiteral("请选择要导入的漫画目录"));
        return;
    }
    beginComicImport(QDir::cleanPath(QFileInfo(source).absoluteFilePath()), QString(), QString(),
                     QString());
}

void ComicLibrary::importLibraryComic(int index)
{
    if (m_importing)
        return;
    if (index < 0 || index >= m_importCandidateData.size()) {
        setNotice(QStringLiteral("请选择要导入的漫画"));
        return;
    }

    const ImportCandidateData candidate = m_importCandidateData.at(index);
    if (candidate.imported && !candidate.needsUpdate) {
        setNotice(QStringLiteral("《%1》已经导入").arg(candidate.title));
        return;
    }
    const QString sourceRoot = resolveImportSourcePath();
    const QString sourcePath = QDir(sourceRoot).filePath(candidate.sourceDir);
    if (!QFileInfo(sourcePath).isDir()) {
        setNotice(QStringLiteral("漫画源目录不存在：%1").arg(candidate.title));
        refreshImportCandidates();
        return;
    }
    beginComicImport(sourcePath, candidate.sourceDir, candidate.sourceVersion,
                     candidate.needsUpdate ? candidate.targetDir : QString());
}

void ComicLibrary::beginComicImport(const QString &sourcePath, const QString &sourceDir,
                                    const QString &sourceVersion, const QString &replaceDir)
{
    if (m_importing)
        return;
    if (m_rootPath.isEmpty()) {
        setNotice(QStringLiteral("请先在设置里配置私有根目录"));
        return;
    }
    if (!QFileInfo(sourcePath).isDir()) {
        setNotice(QStringLiteral("漫画目录不存在"));
        return;
    }

    // 不能把漫画库自身（或它的上级目录）再次导入，避免自我复制
    const QString destRoot = QDir::cleanPath(QFileInfo(m_rootPath).absoluteFilePath());
    const QString canonicalSource = QFileInfo(sourcePath).canonicalFilePath();
    const QString canonicalDest = QFileInfo(destRoot).canonicalFilePath();
    if (!canonicalSource.isEmpty() && !canonicalDest.isEmpty()
        && (canonicalSource == canonicalDest
            || canonicalSource.startsWith(canonicalDest + QLatin1Char('/'))
            || canonicalDest.startsWith(canonicalSource + QLatin1Char('/')))) {
        setNotice(QStringLiteral("不能导入漫画库所在目录"));
        return;
    }

    m_importing = true;
    m_importStatus = replaceDir.isEmpty() ? QStringLiteral("正在扫描漫画…")
                                         : QStringLiteral("正在检查更新…");
    emit importingChanged();
    emit importStatusChanged();

    const auto progress = [this](const QString &text) {
        QMetaObject::invokeMethod(
            this,
            [this, text]() {
                if (!m_importing)
                    return;
                m_importStatus = text;
                emit importStatusChanged();
            },
            Qt::QueuedConnection);
    };

    QPointer<ComicLibrary> self(this);
    (void)QtConcurrent::run([self, sourcePath, sourceDir, sourceVersion, replaceDir, destRoot,
                             progress]() {
        if (!self)
            return;
        ImportComic data;
        QString error;
        bool ok = scanComicSource(sourcePath, &data, &error);
        if (ok) {
            data.sourceDir = sourceDir;
            data.sourceVersion = sourceVersion;
            ok = importComicData(destRoot, data, &error, progress, replaceDir);
        }
        if (ok && !replaceDir.isEmpty()) {
            progress(QStringLiteral("正在清理旧版本…"));
            QDir(QDir(destRoot).filePath(replaceDir)).removeRecursively();
        }
        const QString title = data.title;
        const int chapterCount = data.chapters.size();
        const bool updated = !replaceDir.isEmpty();

        QMetaObject::invokeMethod(
            self.data(),
            [self, ok, error, title, chapterCount, updated]() {
                if (!self)
                    return;
                self->m_importing = false;
                if (ok) {
                    self->m_importStatus =
                        QStringLiteral("%1完成：%2")
                            .arg(updated ? QStringLiteral("更新") : QStringLiteral("导入"),
                                 title.isEmpty() ? QStringLiteral("未命名漫画") : title);
                    self->refresh();
                    self->refreshImportCandidates();
                    self->setNotice(QStringLiteral("%1《%2》，共 %3 章")
                                        .arg(updated ? QStringLiteral("已更新")
                                                     : QStringLiteral("已导入"),
                                             title.isEmpty() ? QStringLiteral("未命名漫画")
                                                             : title)
                                        .arg(chapterCount));
                } else {
                    self->m_importStatus = QStringLiteral("导入失败");
                    self->setNotice(error.isEmpty() ? QStringLiteral("导入失败") : error);
                }
                emit self->importingChanged();
                emit self->importStatusChanged();
            },
            Qt::QueuedConnection);
    });
}

void ComicLibrary::restoreComicToExport(int index)
{
    QString exportDir = m_exportPath;
    if (exportDir.isEmpty() && !m_rootPath.isEmpty()) {
        // 兜底：漫画库在 <私有根>/导入/漫画，导出目录在 <私有根>/导出/漫画
        exportDir = QDir::cleanPath(
            QDir(QFileInfo(m_rootPath).absolutePath()).filePath(QStringLiteral("../导出/漫画")));
    }
    if (exportDir.isEmpty()) {
        setNotice(QStringLiteral("请先在设置里配置私有根目录"));
        return;
    }
    if (!QDir().mkpath(exportDir)) {
        setNotice(QStringLiteral("无法创建导出目录：") + exportDir);
        return;
    }
    restoreComic(index, QUrl::fromLocalFile(exportDir));
}

void ComicLibrary::restoreComic(int index, const QUrl &destDir)
{
    if (m_restoring)
        return;

    const int idx = (index >= 0 && index < m_comicData.size()) ? index : m_currentComic;
    if (idx < 0 || idx >= m_comicData.size()) {
        setNotice(QStringLiteral("请先打开要导出的漫画"));
        return;
    }
    if (m_rootPath.isEmpty()) {
        setNotice(QStringLiteral("请先在设置里配置私有根目录"));
        return;
    }

    QString dest = destDir.isLocalFile() ? destDir.toLocalFile() : destDir.toString();
    dest = dest.trimmed();
    if (dest.isEmpty() || !QFileInfo(dest).isDir()) {
        setNotice(QStringLiteral("请选择恢复到的目录"));
        return;
    }
    const QString destPath = QDir::cleanPath(QFileInfo(dest).absoluteFilePath());
    const QString libraryRoot = QDir::cleanPath(QFileInfo(m_rootPath).absoluteFilePath());
    if (destPath == libraryRoot || destPath.startsWith(libraryRoot + QLatin1Char('/'))) {
        setNotice(QStringLiteral("恢复目录不能放在漫画库里"));
        return;
    }

    const ComicData comic = m_comicData.at(idx);
    const QString comicDir = QDir(m_rootPath).filePath(comic.dir);
    const QString title = comic.title.isEmpty() ? QStringLiteral("未命名漫画") : comic.title;

    m_restoring = true;
    m_restoreStatus = QStringLiteral("正在导出…");
    emit restoringChanged();
    emit restoreStatusChanged();

    const std::function<void(const QString &)> progress = [this](const QString &text) {
        QMetaObject::invokeMethod(
            this,
            [this, text]() {
                if (!m_restoring)
                    return;
                m_restoreStatus = text;
                emit restoreStatusChanged();
            },
            Qt::QueuedConnection);
    };

    (void)QtConcurrent::run([this, comic, comicDir, destPath, title, progress]() {
        QString error;
        int restored = 0;
        int chaptersRestored = 0;
        const QString outRoot =
            QDir(destPath).filePath(safeRestoreName(title));
        if (!QDir().mkpath(outRoot)) {
            error = QStringLiteral("无法创建恢复目录");
        }

        // 封面：还原成“封面.<后缀>”
        if (error.isEmpty() && !comic.cover.isEmpty()) {
            const QString coverSrc = QDir(comicDir).filePath(comic.cover);
            if (QFileInfo::exists(coverSrc)) {
                const QString coverOut = QDir(outRoot).filePath(
                    QStringLiteral("封面.") + restoreSuffix(coverSrc));
                if (!QFile::copy(coverSrc, coverOut))
                    QFile::remove(coverOut);
            }
        }

        for (int ci = 0; ci < comic.chapters.size() && error.isEmpty(); ++ci) {
            const ChapterData &chapter = comic.chapters.at(ci);
            const QString chapterBase = chapter.name.isEmpty() ? chapter.label : chapter.name;
            const QString folder = safeRestoreName(
                QStringLiteral("%1 %2")
                    .arg(ci + 1, 3, 10, QLatin1Char('0'))
                    .arg(chapterBase.isEmpty()
                             ? QStringLiteral("第%1章").arg(chapter.number > 0 ? chapter.number : ci + 1)
                             : chapterBase));
            const QString chapterOut = QDir(outRoot).filePath(folder);
            if (!QDir().mkpath(chapterOut)) {
                error = QStringLiteral("无法创建章节目录：") + folder;
                break;
            }
            const QString chapterDir = QDir(comicDir).filePath(chapter.dir);
            for (int pi = 0; pi < chapter.pages.size(); ++pi) {
                const QString src = QDir(chapterDir).filePath(chapter.pages.at(pi));
                if (!QFileInfo::exists(src))
                    continue;
                const QString pageOut = QDir(chapterOut).filePath(
                    QStringLiteral("%1.%2")
                        .arg(pi + 1, 3, 10, QLatin1Char('0'))
                        .arg(restoreSuffix(src)));
                if (QFile::exists(pageOut))
                    QFile::remove(pageOut);
                // QFile::copy 不覆盖，先删掉同名旧文件；复制失败说明磁盘/权限问题
                if (!QFile::copy(src, pageOut)) {
                    error = QStringLiteral("写入失败：") + pageOut;
                    break;
                }
                ++restored;
                if (progress && restored % 20 == 0)
                    progress(QStringLiteral("正在导出：%1 页").arg(restored));
            }
            if (error.isEmpty())
                ++chaptersRestored;
        }

        QMetaObject::invokeMethod(
            this,
            [this, error, restored, chaptersRestored, outRoot, title]() {
                m_restoring = false;
                if (error.isEmpty()) {
                    m_restoreStatus = QStringLiteral("导出完成：%1 页").arg(restored);
                    setNotice(QStringLiteral("已导出《%1》%2 章 %3 页 → %4")
                                  .arg(title)
                                  .arg(chaptersRestored)
                                  .arg(restored)
                                  .arg(outRoot));
                } else {
                    m_restoreStatus = QStringLiteral("导出失败");
                    setNotice(error);
                }
                emit restoringChanged();
                emit restoreStatusChanged();
                emit restoreFinished(error.isEmpty(), error.isEmpty() ? outRoot : error);
            },
            Qt::QueuedConnection);
    });
}

QString ComicLibrary::imageUrl(const QString &path) const
{
    return QStringLiteral("image://comic/")
           + QString::fromLatin1(QUrl::toPercentEncoding(path));
}

bool ComicLibrary::isSafeSegment(const QString &name) const
{
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral(".."))
        return false;
    return !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\'));
}

bool ComicLibrary::isUnderRoot(const QString &path) const
{
    if (m_rootPath.isEmpty())
        return false;
    const QString root = QDir::cleanPath(QFileInfo(m_rootPath).absoluteFilePath());
    const QString candidate = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (candidate != root && !candidate.startsWith(root + QLatin1Char('/')))
        return false;

    // 文件存在时再用 canonical path 兜底一次，防止符号链接逃逸
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    const QString canonicalPath = QFileInfo(candidate).canonicalFilePath();
    if (!canonicalRoot.isEmpty() && !canonicalPath.isEmpty()) {
        return canonicalPath == canonicalRoot
               || canonicalPath.startsWith(canonicalRoot + QLatin1Char('/'));
    }
    return true;
}

void ComicLibrary::setNotice(const QString &text)
{
    if (m_notice == text)
        return;
    m_notice = text;
    emit noticeChanged();
}

void ComicLibrary::clearNotice()
{
    setNotice(QString());
}

void ComicLibrary::refresh()
{
    // 刷新前记住当前漫画/章节，重扫后按目录恢复，避免章节列表被清空
    QString previousComicDir;
    QString previousChapterDir;
    if (const ComicData *comic = currentComicData()) {
        previousComicDir = comic->dir;
        if (const ChapterData *chapter = chapterByRawIndex(m_currentChapter))
            previousChapterDir = chapter->dir;
    }

    m_currentComic = -1;
    m_currentChapter = -1;
    m_comics.clear();
    m_chapters.clear();
    m_pages.clear();
    m_comicData.clear();

    emit currentComicChanged();
    emit currentChapterChanged();
    emit chaptersChanged();
    emit pagesChanged();

    if (m_rootPath.isEmpty()) {
        setNotice(QStringLiteral("请选择漫画目录"));
        emit comicsChanged();
        return;
    }

    QDir root(m_rootPath);
    if (!root.exists()) {
        setNotice(QStringLiteral("漫画目录不存在"));
        emit comicsChanged();
        return;
    }

    const QFileInfoList indexFiles = root.entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    if (indexFiles.isEmpty()) {
        setNotice(QStringLiteral("目录里没有找到 *.comicindex.private"));
        emit comicsChanged();
        return;
    }

    const QString indexPath = indexFiles.first().absoluteFilePath();
    QFile indexFile(indexPath);
    if (!indexFile.open(QIODevice::ReadOnly)) {
        setNotice(QStringLiteral("无法读取漫画索引"));
        emit comicsChanged();
        return;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(indexFile.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        setNotice(QStringLiteral("漫画索引不是合法 JSON"));
        emit comicsChanged();
        return;
    }

    const QJsonArray comics = doc.object().value(QStringLiteral("comics")).toArray();
    for (const QJsonValue &value : comics) {
        const QJsonObject obj = value.toObject();
        ComicData comic;
        comic.title = obj.value(QStringLiteral("title")).toString().trimmed();
        comic.subtitle = obj.value(QStringLiteral("subtitle")).toString().trimmed();
        comic.dir = obj.value(QStringLiteral("dir")).toString().trimmed();
        comic.cover = obj.value(QStringLiteral("cover")).toString().trimmed();
        comic.chaptersFile = obj.value(QStringLiteral("chapters")).toString().trimmed();
        comic.sourceDir = obj.value(QStringLiteral("sourceDir")).toString().trimmed();
        comic.sourceVersion = obj.value(QStringLiteral("sourceVersion")).toString().trimmed();

        if (comic.title.isEmpty() || !isSafeSegment(comic.dir))
            continue;

        const QString comicDir = root.filePath(comic.dir);
        if (!QFileInfo(comicDir).isDir() || !isUnderRoot(comicDir))
            continue;

        QString chapterIndexPath;
        if (!comic.chaptersFile.isEmpty() && isSafeSegment(comic.chaptersFile)) {
            chapterIndexPath = QDir(comicDir).filePath(comic.chaptersFile);
        } else {
            const QFileInfoList chapterIndexes = QDir(comicDir).entryInfoList(
                QStringList() << QStringLiteral("*%1").arg(QLatin1String(kChapterIndexSuffix)),
                QDir::Files | QDir::Readable, QDir::Time);
            if (!chapterIndexes.isEmpty())
                chapterIndexPath = chapterIndexes.first().absoluteFilePath();
        }
        if (chapterIndexPath.isEmpty())
            continue;

        QFile chapterFile(chapterIndexPath);
        if (!chapterFile.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError chapterParseError;
        const QJsonDocument chapterDoc =
            QJsonDocument::fromJson(chapterFile.readAll(), &chapterParseError);
        if (chapterParseError.error != QJsonParseError::NoError || !chapterDoc.isObject())
            continue;

        const QJsonArray chapters =
            chapterDoc.object().value(QStringLiteral("chapters")).toArray();
        for (const QJsonValue &chapterValue : chapters) {
            const QJsonObject chapterObj = chapterValue.toObject();
            ChapterData chapter;
            chapter.number = chapterObj.value(QStringLiteral("number")).toInt();
            chapter.name = chapterObj.value(QStringLiteral("name")).toString().trimmed();
            chapter.label = chapterObj.value(QStringLiteral("label")).toString().trimmed();
            chapter.dir = chapterObj.value(QStringLiteral("dir")).toString().trimmed();
            if (!isSafeSegment(chapter.dir))
                continue;

            const QJsonArray pages = chapterObj.value(QStringLiteral("pages")).toArray();
            for (const QJsonValue &pageValue : pages) {
                const QString page = pageValue.toString().trimmed();
                if (isSafeSegment(page))
                    chapter.pages << page;
            }
            if (chapter.pages.isEmpty())
                continue;
            comic.chapters.append(chapter);
        }

        std::sort(comic.chapters.begin(), comic.chapters.end(),
                  [](const ChapterData &a, const ChapterData &b) {
                      return a.number < b.number;
                  });

        // 封面缺省取第一章第一页
        QString coverPath;
        if (!comic.cover.isEmpty() && isSafeSegment(comic.cover)) {
            const QString candidate = QDir(comicDir).filePath(comic.cover);
            if (QFileInfo::exists(candidate) && isUnderRoot(candidate))
                coverPath = candidate;
        }
        if (coverPath.isEmpty() && !comic.chapters.isEmpty()) {
            const ChapterData &first = comic.chapters.first();
            const QString candidate =
                QDir(QDir(comicDir).filePath(first.dir)).filePath(first.pages.first());
            if (QFileInfo::exists(candidate) && isUnderRoot(candidate))
                coverPath = candidate;
        }
        comic.cover = coverPath;

        m_comicData.append(comic);
    }

    // 置顶顺序优先，再生成网格用的 m_comics（index 即 m_comicData 下标）
    applyPinOrder();
    rebuildComicMaps();

    // 恢复刷新前的漫画/章节选择，让章节列表与阅读器保持原状态
    if (!previousComicDir.isEmpty()) {
        for (int i = 0; i < m_comicData.size(); ++i) {
            if (m_comicData.at(i).dir != previousComicDir)
                continue;
            m_currentComic = i;
            int chapterIndex = -1;
            if (!previousChapterDir.isEmpty()) {
                const QVector<ChapterData> &chapters = m_comicData.at(i).chapters;
                for (int j = 0; j < chapters.size(); ++j) {
                    if (chapters.at(j).dir == previousChapterDir) {
                        chapterIndex = j;
                        break;
                    }
                }
            }
            m_currentChapter = chapterIndex;
            emit currentComicChanged();
            emit currentChapterChanged();
            rebuildChapters();
            rebuildPages();
            break;
        }
    }

    if (m_comics.isEmpty())
        setNotice(QStringLiteral("漫画索引里没有可用的漫画"));
    else
        setNotice(QString());

    emit comicsChanged();
}

void ComicLibrary::applyPinOrder()
{
    if (m_pinOrder.isEmpty() || m_comicData.size() < 2)
        return;
    QHash<QString, int> pinIndex;
    pinIndex.reserve(m_pinOrder.size());
    for (int i = 0; i < m_pinOrder.size(); ++i)
        pinIndex.insert(m_pinOrder.at(i), i);
    QVector<QPair<int, ComicData>> pinned;
    QVector<ComicData> rest;
    rest.reserve(m_comicData.size());
    for (const ComicData &comic : m_comicData) {
        const auto it = pinIndex.constFind(comic.dir);
        if (it == pinIndex.constEnd())
            rest << comic;
        else
            pinned.append(qMakePair(it.value(), comic));
    }
    if (pinned.isEmpty())
        return;
    std::sort(pinned.begin(), pinned.end(),
              [](const QPair<int, ComicData> &a, const QPair<int, ComicData> &b) {
                  return a.first < b.first;
              });
    QVector<ComicData> ordered;
    ordered.reserve(m_comicData.size());
    for (const auto &item : pinned)
        ordered << item.second;
    for (const ComicData &comic : rest)
        ordered << comic;
    m_comicData = ordered;
}

void ComicLibrary::rebuildComicMaps()
{
    for (int index = 0; index < m_comicData.size(); ++index) {
        const ComicData &comic = m_comicData.at(index);
        // 整部漫画隐藏：默认不进网格，开关打开后照常显示并带 hidden 标记
        const bool comicHidden = m_hidden.contains(comicKey(comic));
        if (comicHidden && !m_showHiddenComics)
            continue;

        QVariantMap map;
        map.insert(QStringLiteral("index"), index);
        map.insert(QStringLiteral("title"), comic.title);
        map.insert(QStringLiteral("subtitle"), comic.subtitle);
        map.insert(QStringLiteral("coverUrl"),
                   comic.cover.isEmpty() ? QString() : imageUrl(comic.cover));
        map.insert(QStringLiteral("chapterCount"), comic.chapters.size());
        map.insert(QStringLiteral("hidden"), comicHidden);
        m_comics << map;
    }
}

void ComicLibrary::moveComicToFront(int index)
{
    if (index < 0 || index >= m_comicData.size())
        return;
    const QString title = m_comicData.at(index).title;
    // 顺序表里存全部漫画目录，拖拽/移到最前都用同一份，新漫画自动排后面
    QStringList list;
    list.reserve(m_comicData.size());
    for (const ComicData &comic : m_comicData)
        list << comic.dir;
    list.removeAll(m_comicData.at(index).dir);
    list.prepend(m_comicData.at(index).dir);
    m_pinOrder = list;
    QSettings settings;
    settings.setValue(QStringLiteral("comic/pinOrder"), list);
    refresh();
    setNotice(QStringLiteral("已把《%1》移到最前").arg(title));
}

void ComicLibrary::reorderComic(int from, int to)
{
    if (from < 0 || from >= m_comicData.size() || to < 0 || to >= m_comicData.size()
        || from == to)
        return;
    QStringList list;
    list.reserve(m_comicData.size());
    for (const ComicData &comic : m_comicData)
        list << comic.dir;
    const QString moved = list.takeAt(from);
    list.insert(to, moved);
    m_pinOrder = list;
    QSettings settings;
    settings.setValue(QStringLiteral("comic/pinOrder"), list);
    refresh();
    setNotice(QStringLiteral("已调整漫画顺序"));
}

const ComicLibrary::ComicData *ComicLibrary::currentComicData() const
{
    if (m_currentComic < 0 || m_currentComic >= m_comicData.size())
        return nullptr;
    return &m_comicData.at(m_currentComic);
}

const ComicLibrary::ChapterData *ComicLibrary::chapterByRawIndex(int rawIndex) const
{
    const ComicData *comic = currentComicData();
    if (!comic || rawIndex < 0 || rawIndex >= comic->chapters.size())
        return nullptr;
    return &comic->chapters.at(rawIndex);
}

QString ComicLibrary::currentComicTitle() const
{
    const ComicData *comic = currentComicData();
    return comic ? comic->title : QString();
}

QString ComicLibrary::currentComicSubtitle() const
{
    const ComicData *comic = currentComicData();
    return comic ? comic->subtitle : QString();
}

QString ComicLibrary::currentChapterTitle() const
{
    const ComicData *comic = currentComicData();
    const ChapterData *chapter = chapterByRawIndex(m_currentChapter);
    if (!comic || !chapter)
        return QString();
    const QString label = chapter->label.isEmpty()
                              ? QStringLiteral("第%1章").arg(chapter->number)
                              : chapter->label;
    if (chapter->name.isEmpty())
        return label;
    return label + QLatin1Char(' ') + chapter->name;
}

QString ComicLibrary::comicKey(const ComicData &comic) const
{
    return comic.dir + QLatin1Char('|');
}

QString ComicLibrary::chapterKey(const ComicData &comic, const ChapterData &chapter) const
{
    return comic.dir + QLatin1Char('|') + chapter.dir;
}

QString ComicLibrary::pageKey(const ComicData &comic, const ChapterData &chapter,
                              const QString &page) const
{
    return comic.dir + QLatin1Char('|') + chapter.dir + QLatin1Char('|') + page;
}

void ComicLibrary::openComic(int index)
{
    if (index < 0 || index >= m_comicData.size())
        return;
    m_currentComic = index;
    m_currentChapter = -1;
    m_chapters.clear();
    m_pages.clear();
    emit currentComicChanged();
    emit currentChapterChanged();
    rebuildChapters();
    emit pagesChanged();
}

void ComicLibrary::openChapter(int rawIndex)
{
    if (!chapterByRawIndex(rawIndex))
        return;
    m_currentChapter = rawIndex;
    rebuildPages();
    emit currentChapterChanged();
}

void ComicLibrary::rebuildChapters()
{
    m_chapters.clear();
    const ComicData *comic = currentComicData();
    if (!comic) {
        emit chaptersChanged();
        return;
    }

    for (int i = 0; i < comic->chapters.size(); ++i) {
        const ChapterData &chapter = comic->chapters.at(i);
        const bool hidden = m_hidden.contains(chapterKey(*comic, chapter));
        if (hidden && !m_showHiddenChapters)
            continue;

        QVariantMap map;
        map.insert(QStringLiteral("rawIndex"), i);
        map.insert(QStringLiteral("label"),
                   chapter.label.isEmpty() ? QStringLiteral("第%1章").arg(chapter.number)
                                           : chapter.label);
        map.insert(QStringLiteral("name"), chapter.name);
        map.insert(QStringLiteral("pageCount"), chapter.pages.size());
        map.insert(QStringLiteral("hidden"), hidden);
        m_chapters << map;
    }

    if (m_currentChapter >= 0) {
        bool visible = false;
        for (const QVariant &value : m_chapters) {
            if (value.toMap().value(QStringLiteral("rawIndex")).toInt() == m_currentChapter) {
                visible = true;
                break;
            }
        }
        if (!visible) {
            m_currentChapter = -1;
            m_pages.clear();
            emit currentChapterChanged();
            emit pagesChanged();
        }
    }

    emit chaptersChanged();
}

void ComicLibrary::rebuildPages()
{
    m_pages.clear();
    const ComicData *comic = currentComicData();
    const ChapterData *chapter = chapterByRawIndex(m_currentChapter);
    if (!comic || !chapter) {
        emit pagesChanged();
        return;
    }

    const QString comicDir = QDir(m_rootPath).filePath(comic->dir);
    const QString chapterDir = QDir(comicDir).filePath(chapter->dir);
    for (int i = 0; i < chapter->pages.size(); ++i) {
        const QString &page = chapter->pages.at(i);
        const bool hidden = m_hidden.contains(pageKey(*comic, *chapter, page));
        if (hidden && !m_showHiddenPages)
            continue;
        const QString path = QDir(chapterDir).filePath(page);
        if (!isUnderRoot(path))
            continue;

        QVariantMap map;
        map.insert(QStringLiteral("rawIndex"), i);
        map.insert(QStringLiteral("pageName"), page);
        map.insert(QStringLiteral("url"), imageUrl(path));
        map.insert(QStringLiteral("hidden"), hidden);
        m_pages << map;
    }
    emit pagesChanged();
}

void ComicLibrary::nextChapter()
{
    if (m_chapters.isEmpty())
        return;
    int position = -1;
    for (int i = 0; i < m_chapters.size(); ++i) {
        if (m_chapters.at(i).toMap().value(QStringLiteral("rawIndex")).toInt()
            == m_currentChapter) {
            position = i;
            break;
        }
    }
    if (position < 0)
        position = 0;
    const int next = qMin(position + 1, m_chapters.size() - 1);
    if (next != position)
        openChapter(m_chapters.at(next).toMap().value(QStringLiteral("rawIndex")).toInt());
}

void ComicLibrary::prevChapter()
{
    if (m_chapters.isEmpty())
        return;
    int position = -1;
    for (int i = 0; i < m_chapters.size(); ++i) {
        if (m_chapters.at(i).toMap().value(QStringLiteral("rawIndex")).toInt()
            == m_currentChapter) {
            position = i;
            break;
        }
    }
    if (position < 0)
        position = 0;
    const int previous = qMax(position - 1, 0);
    if (previous != position)
        openChapter(m_chapters.at(previous).toMap().value(QStringLiteral("rawIndex")).toInt());
}

void ComicLibrary::hideChapter(int rawIndex, bool hidden)
{
    const ComicData *comic = currentComicData();
    const ChapterData *chapter = chapterByRawIndex(rawIndex);
    if (!comic || !chapter)
        return;
    const QString key = chapterKey(*comic, *chapter);
    if (hidden)
        m_hidden.insert(key);
    else
        m_hidden.remove(key);
    saveHidden();
    rebuildChapters();
}

void ComicLibrary::hidePage(int rawIndex, bool hidden)
{
    const ComicData *comic = currentComicData();
    const ChapterData *chapter = chapterByRawIndex(m_currentChapter);
    if (!comic || !chapter || rawIndex < 0 || rawIndex >= chapter->pages.size())
        return;
    const QString key = pageKey(*comic, *chapter, chapter->pages.at(rawIndex));
    if (hidden)
        m_hidden.insert(key);
    else
        m_hidden.remove(key);
    saveHidden();
    rebuildPages();
}

void ComicLibrary::hidePages(const QVariantList &rawIndexes, bool hidden)
{
    const ComicData *comic = currentComicData();
    const ChapterData *chapter = chapterByRawIndex(m_currentChapter);
    if (!comic || !chapter)
        return;
    bool changed = false;
    for (const QVariant &v : rawIndexes) {
        bool ok = false;
        const int rawIndex = v.toInt(&ok);
        if (!ok || rawIndex < 0 || rawIndex >= chapter->pages.size())
            continue;
        const QString key = pageKey(*comic, *chapter, chapter->pages.at(rawIndex));
        if (hidden) {
            if (!m_hidden.contains(key)) {
                m_hidden.insert(key);
                changed = true;
            }
        } else {
            if (m_hidden.remove(key))
                changed = true;
        }
    }
    if (changed) {
        saveHidden();
        rebuildPages();
    }
}

void ComicLibrary::deleteComic(int index)
{
    if (m_deleting)
        return;
    if (index < 0 || index >= m_comicData.size())
        return;
    const ComicData &comic = m_comicData.at(index);
    if (!isSafeSegment(comic.dir))
        return;
    const QString rootPath = m_rootPath;
    const QString comicDirName = comic.dir;
    const QString comicDir = QDir(rootPath).filePath(comicDirName);
    if (!QFileInfo(comicDir).isDir() || !isUnderRoot(comicDir)) {
        setNotice(QStringLiteral("漫画目录不存在"));
        refresh();
        return;
    }

    const QString title = comic.title.isEmpty() ? comicDirName : comic.title;
    m_deleting = true;
    m_deleteProgress = -1;
    m_deleteStatus = QStringLiteral("正在统计《%1》的文件…").arg(title);
    emit deletingChanged();
    emit deleteProgressChanged();
    emit deleteStatusChanged();

    // 大漫画（1 GB 级约 2 万个小文件）逐个 unlink 会卡住 GUI 线程几分钟，
    // 放到后台线程删除，并把文件数/百分比回调到 QML 进度弹窗。
    QPointer<ComicLibrary> self(this);
    (void)QtConcurrent::run([self, rootPath, comicDir, comicDirName, title]() {
        if (!self)
            return;
        QStringList files;
        QDirIterator fileIt(comicDir, QDir::Files | QDir::Hidden | QDir::System,
                            QDirIterator::Subdirectories);
        while (fileIt.hasNext())
            files.append(fileIt.next());
        const int total = files.size();

        QMetaObject::invokeMethod(
            self.data(),
            [self, total, title]() {
                if (!self)
                    return;
                self->m_deleteProgress = 0;
                self->m_deleteStatus = total > 0
                    ? QStringLiteral("正在删除《%1》… 0 / %2").arg(title).arg(total)
                    : QStringLiteral("正在删除《%1》…").arg(title);
                emit self->deleteProgressChanged();
                emit self->deleteStatusChanged();
            },
            Qt::QueuedConnection);

        bool ok = true;
        int done = 0;
        for (const QString &path : files) {
            if (!QFile::remove(path) && QFileInfo::exists(path))
                ok = false;
            ++done;
            if (done % 50 != 0 && done != total)
                continue;
            const int percent = total > 0 ? int((qint64(done) * 100) / total) : 100;
            const QString text =
                QStringLiteral("正在删除《%1》… %2 / %3").arg(title).arg(done).arg(total);
            QMetaObject::invokeMethod(
                self.data(),
                [self, percent, text]() {
                    if (!self)
                        return;
                    self->m_deleteProgress = percent;
                    self->m_deleteStatus = text;
                    emit self->deleteProgressChanged();
                    emit self->deleteStatusChanged();
                },
                Qt::QueuedConnection);
        }

        // 文件删完后自底向上移除空目录；QDirIterator 不能边遍历边删父目录，先收集路径。
        QStringList dirs;
        QDirIterator dirIt(comicDir, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden
                                        | QDir::System,
                           QDirIterator::Subdirectories);
        while (dirIt.hasNext())
            dirs.append(dirIt.next());
        std::sort(dirs.begin(), dirs.end(),
                  [](const QString &a, const QString &b) { return a.size() > b.size(); });
        for (const QString &dir : dirs) {
            if (!QDir().rmdir(dir) && QFileInfo::exists(dir))
                ok = false;
        }
        if (!QDir().rmdir(comicDir) && QFileInfo::exists(comicDir))
            ok = false;

        QMetaObject::invokeMethod(
            self.data(),
            [self, rootPath, comicDirName, title, ok]() {
                if (!self)
                    return;
                self->finishDeleteComic(rootPath, comicDirName, title, ok);
            },
            Qt::QueuedConnection);
    });
}

void ComicLibrary::finishDeleteComic(const QString &rootPath, const QString &comicDirName,
                                     const QString &title, bool ok)
{
    if (ok) {
        // 从所有总索引中移除对应条目；某索引变空则删掉该索引文件
        QDir root(rootPath);
        const QFileInfoList roots = root.entryInfoList(
            QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
            QDir::Files | QDir::Readable, QDir::NoSort);
        for (const QFileInfo &info : roots) {
            QJsonObject json;
            if (!readJsonObject(info.absoluteFilePath(), &json, nullptr))
                continue;
            const QJsonArray oldArray = json.value(QStringLiteral("comics")).toArray();
            QJsonArray newArray;
            bool changed = false;
            for (const QJsonValue &value : oldArray) {
                const QJsonObject obj = value.toObject();
                if (obj.value(QStringLiteral("dir")).toString().trimmed() == comicDirName) {
                    changed = true;
                    continue;
                }
                newArray.append(value);
            }
            if (!changed)
                continue;
            if (newArray.isEmpty())
                QFile::remove(info.absoluteFilePath());
            else {
                json.insert(QStringLiteral("comics"), newArray);
                writeJsonObject(info.absoluteFilePath(), json, nullptr);
            }
        }

        // 清掉该漫画遗留的隐藏状态（chapterKey / pageKey 都以 "dir|" 开头）
        const QString prefix = comicDirName + QLatin1Char('|');
        bool hiddenChanged = false;
        for (auto it = m_hidden.begin(); it != m_hidden.end();) {
            if (it->startsWith(prefix))
                it = m_hidden.erase(it), hiddenChanged = true;
            else
                ++it;
        }
        if (hiddenChanged)
            saveHidden();

        if (m_currentComic >= 0 && m_currentComic < m_comicData.size()
            && m_comicData.at(m_currentComic).dir == comicDirName) {
            m_currentComic = -1;
            m_currentChapter = -1;
        }
        refresh();
        m_deleteProgress = 100;
        m_deleteStatus = QStringLiteral("已删除《%1》").arg(title);
        setNotice(m_deleteStatus);
    } else {
        m_deleteProgress = 0;
        m_deleteStatus = QStringLiteral("删除《%1》失败，部分文件可能仍被占用").arg(title);
        setNotice(m_deleteStatus);
    }
    emit deleteProgressChanged();
    emit deleteStatusChanged();
    m_deleting = false;
    emit deletingChanged();
}

void ComicLibrary::hideComic(int index, bool hidden)
{
    if (index < 0 || index >= m_comicData.size())
        return;
    const QString key = comicKey(m_comicData.at(index));
    if (hidden) {
        if (m_hidden.contains(key))
            return;
        m_hidden.insert(key);
    } else {
        if (!m_hidden.remove(key))
            return;
    }
    saveHidden();
    // 网格是按 comics 列表过滤出来的，隐藏状态变了要整体重建
    refresh();
}

void ComicLibrary::setShowHiddenComics(bool value)
{
    if (m_showHiddenComics == value)
        return;
    m_showHiddenComics = value;
    QSettings().setValue(QStringLiteral("comic/showHiddenComics"), value);
    emit showHiddenComicsChanged();
    refresh();
}

void ComicLibrary::setShowHiddenChapters(bool value)
{
    if (m_showHiddenChapters == value)
        return;
    m_showHiddenChapters = value;
    QSettings().setValue(QStringLiteral("comic/showHiddenChapters"), value);
    emit showHiddenChaptersChanged();
    rebuildChapters();
}

void ComicLibrary::setShowHiddenPages(bool value)
{
    if (m_showHiddenPages == value)
        return;
    m_showHiddenPages = value;
    QSettings().setValue(QStringLiteral("comic/showHiddenPages"), value);
    emit showHiddenPagesChanged();
    rebuildPages();
}

void ComicLibrary::syncToAndroid()
{
    if (m_syncing || m_packageSent)
        return;
    if (m_rootPath.isEmpty() || !QDir(m_rootPath).exists()) {
        setNotice(QStringLiteral("请先选择有效的漫画目录"));
        return;
    }
    if (m_comicData.isEmpty()) {
        setNotice(QStringLiteral("漫画库里没有漫画"));
        return;
    }

    QVector<int> queue;
    queue.reserve(m_comicData.size());
    for (int i = 0; i < m_comicData.size(); ++i)
        queue.append(i);
    startBatchSync(queue, true);
}

void ComicLibrary::syncComics(const QVariantList &indexes)
{
    if (m_syncing || m_packageSent)
        return;
    if (m_rootPath.isEmpty() || !QDir(m_rootPath).exists()) {
        setNotice(QStringLiteral("请先选择有效的漫画目录"));
        return;
    }
    if (m_comicData.isEmpty()) {
        setNotice(QStringLiteral("漫画库里没有漫画"));
        return;
    }

    QVector<int> queue;
    QSet<int> seen;
    for (const QVariant &value : indexes) {
        const int index = value.toInt();
        if (index < 0 || index >= m_comicData.size() || seen.contains(index))
            continue;
        seen.insert(index);
        queue.append(index);
    }
    if (queue.isEmpty()) {
        setNotice(QStringLiteral("请先勾选要发送的漫画"));
        return;
    }
    startBatchSync(queue, false);
}

void ComicLibrary::startBatchSync(const QVector<int> &queue, bool wholeLibrary)
{
    // 逐部串行发送。每部单独打包（50–650MB），手机端按“整部覆盖”导入，
    // 避免把整个库打成 1.7GB 的单包（手机上要解压几十分钟、且中途没有任何进度）
    m_syncQueue = queue;
    m_syncQueueTotal = m_syncQueue.size();
    m_syncQueueDone = 0;
    m_batchSync = true;
    m_batchWholeLibrary = wholeLibrary;
    m_preparing = false;
    m_preparedReady = false;
    m_sendNextWhenPrepared = false;
    m_preparedZip.clear();
    m_preparedMode.clear();
    m_preparedTitle.clear();
    m_preparedIndex = -1;
    m_packaging = false;
    m_packageProgress = 0;
    sendNextComicInBatch();
}

void ComicLibrary::syncComic(int index)
{
    if (m_syncing || m_packageSent)
        return;
    const int idx = (index >= 0 && index < m_comicData.size()) ? index : m_currentComic;
    if (idx < 0 || idx >= m_comicData.size()) {
        setNotice(QStringLiteral("请先打开一部漫画"));
        return;
    }
    m_batchSync = false;
    m_syncQueue.clear();

    const ComicData &comic = m_comicData.at(idx);
    const QString title = comic.title.isEmpty() ? QStringLiteral("未命名漫画") : comic.title;
    packageComicChapters(idx, comic.chapters, QStringLiteral("replace"),
                         QStringLiteral("正在打包《%1》%2 章…")
                             .arg(title)
                             .arg(comic.chapters.size()));
}

void ComicLibrary::sendNextComicInBatch()
{
    // 下一部还在后台打包，先等它，避免同一时间打两个包
    if (m_preparing) {
        m_sendNextWhenPrepared = true;
        if (m_syncStatus.indexOf(QStringLiteral("等待下一部打包")) < 0) {
            m_syncStatus = QStringLiteral("当前一部已发送，等待下一部打包完成…");
            emit syncStatusChanged();
        }
        return;
    }

    // 后台预打包已就绪：直接把现成 zip 交给发送通道
    if (m_preparedReady && !m_preparedZip.isEmpty()) {
        const QString zipPath = m_preparedZip;
        const QString mode = m_preparedMode;
        const QString title = m_preparedTitle;
        m_preparedZip.clear();
        m_preparedMode.clear();
        m_preparedTitle.clear();
        m_preparedReady = false;
        m_preparedIndex = -1;

        m_pendingZip = zipPath;
        m_packageSent = true;
        m_sendComicTitle = title;
        m_syncStatus = QStringLiteral("等待手机接收…");
        emit syncStatusChanged();
        emit packageReady(zipPath, QStringLiteral("comic-sync.zip"), mode,
                          m_syncQueue.size());
        // 这一部开始发送后，继续把再下一部提前打包
        prepareNextComicInBatch();
        return;
    }

    if (m_syncQueue.isEmpty()) {
        const int done = m_syncQueueDone;
        const bool any = done > 0;
        const QString batchName = m_batchWholeLibrary ? QStringLiteral("整库同步")
                                                       : QStringLiteral("批量同步");
        m_batchSync = false;
        m_syncing = false;
        m_sendComicTitle.clear();
        m_syncStatus = any ? QStringLiteral("%1完成：%2 部").arg(batchName).arg(done)
                           : QStringLiteral("%1已取消").arg(batchName);
        emit syncingChanged();
        emit syncStatusChanged();
        if (any)
            setNotice(QStringLiteral("%1完成，共 %2 部").arg(batchName).arg(done));
        return;
    }

    const int index = m_syncQueue.takeFirst();
    if (index < 0 || index >= m_comicData.size()) {
        // 排队期间库被刷新/删过，跳过失效项接着发
        sendNextComicInBatch();
        return;
    }
    const ComicData &comic = m_comicData.at(index);
    const QString title = comic.title.isEmpty() ? QStringLiteral("未命名漫画") : comic.title;
    if (!packageComicChapters(index, comic.chapters, QStringLiteral("replace"),
                              QStringLiteral("正在打包《%1》(%2/%3)…")
                                  .arg(title)
                                  .arg(m_syncQueueDone + 1)
                                  .arg(m_syncQueueTotal),
                              false, title)) {
        sendNextComicInBatch();
    }
}

void ComicLibrary::prepareNextComicInBatch()
{
    if (!m_batchSync || m_preparing || m_preparedReady || m_syncQueue.isEmpty())
        return;

    int index = m_syncQueue.takeFirst();
    while (index < 0 || index >= m_comicData.size()) {
        if (m_syncQueue.isEmpty())
            return;
        index = m_syncQueue.takeFirst();
    }

    const ComicData &comic = m_comicData.at(index);
    const QString title = comic.title.isEmpty() ? QStringLiteral("未命名漫画") : comic.title;
    const QString status =
        m_sendComicTitle.isEmpty()
            ? QStringLiteral("正在打包《%1》…").arg(title)
            : QStringLiteral("正在发送《%1》；后台打包《%2》…").arg(m_sendComicTitle, title);

    m_preparing = true;
    m_preparedIndex = index;
    if (!packageComicChapters(index, comic.chapters, QStringLiteral("replace"),
                              status, true, title)) {
        m_preparing = false;
        m_preparedIndex = -1;
        m_preparedZip.clear();
        m_preparedMode.clear();
        m_preparedTitle.clear();
        m_preparedReady = false;
        if (m_sendNextWhenPrepared) {
            m_sendNextWhenPrepared = false;
            sendNextComicInBatch();
        } else {
            prepareNextComicInBatch();
        }
    }
}

void ComicLibrary::syncChapters(const QVariantList &rawIndexes)
{
    if (m_syncing || m_packageSent)
        return;

    if (m_currentComic < 0 || m_currentComic >= m_comicData.size()) {
        setNotice(QStringLiteral("请先打开一部漫画"));
        return;
    }
    if (m_rootPath.isEmpty() || !QDir(m_rootPath).exists()) {
        setNotice(QStringLiteral("请先选择有效的漫画目录"));
        return;
    }
    // 没勾章节 = 整部漫画，按“整部覆盖”同步当前这部
    if (rawIndexes.isEmpty()) {
        syncComic(m_currentComic);
        return;
    }

    QVector<ChapterData> picked;
    for (const QVariant &value : rawIndexes) {
        const ChapterData *chapter = chapterByRawIndex(value.toInt());
        if (!chapter)
            continue;
        bool exists = false;
        for (const ChapterData &item : picked) {
            if (item.dir == chapter->dir) {
                exists = true;
                break;
            }
        }
        if (!exists)
            picked.append(*chapter);
    }
    if (picked.isEmpty()) {
        setNotice(QStringLiteral("没有可发送的章节"));
        return;
    }
    std::sort(picked.begin(), picked.end(),
              [](const ChapterData &a, const ChapterData &b) { return a.number < b.number; });

    m_batchSync = false;
    m_syncQueue.clear();
    packageComicChapters(m_currentComic, picked, QStringLiteral("merge"),
                         QStringLiteral("正在打包 %1 章…").arg(picked.size()));
}

bool ComicLibrary::packageComicChapters(int comicIndex, const QVector<ChapterData> &picked,
                                        const QString &mode, const QString &statusText,
                                        bool prepareOnly, const QString &title)
{
    if (comicIndex < 0 || comicIndex >= m_comicData.size()) {
        setNotice(QStringLiteral("漫画不存在，可能已被删除"));
        return false;
    }
    const ComicData &comic = m_comicData.at(comicIndex);
    const QString comicRoot = m_rootPath;
    const QString comicDir = comic.dir;
    const QString comicTitle = comic.title;
    const QString comicSubtitle = comic.subtitle;
    const QString comicCover = comic.cover;
    const QString chapterIndexName = comic.chaptersFile;
    // 封面字段可能被历史数据写成绝对路径，索引里必须只留文件名，手机端才认
    QString coverName = comicCover;
    if (!coverName.isEmpty() && !isSafeSegment(coverName))
        coverName = QFileInfo(comicCover).fileName();
    if (!isSafeSegment(comicDir) || !isSafeSegment(chapterIndexName)) {
        setNotice(QStringLiteral("漫画目录结构异常，无法打包"));
        return false;
    }
    if (picked.isEmpty()) {
        setNotice(QStringLiteral("没有可发送的章节"));
        return false;
    }

    QDir rootDir(comicRoot);
    // 只带上这些章节的图片 + 封面，绝不带上别的漫画
    QStringList files;
    for (const ChapterData &chapter : picked) {
        const QString chapterPath = QDir(rootDir.filePath(comicDir)).filePath(chapter.dir);
        QDirIterator it(chapterPath,
                        QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            files << rootDir.relativeFilePath(it.next());
    }
    if (!comicCover.isEmpty()) {
        const QString coverPath =
            QDir(rootDir.filePath(comicDir)).filePath(coverName.isEmpty() ? comicCover : coverName);
        if (QFileInfo::exists(coverPath))
            files << rootDir.relativeFilePath(coverPath);
    }
    if (files.isEmpty()) {
        setNotice(QStringLiteral("选中的章节里没有图片"));
        return false;
    }

    // 章节索引：只保留这些章节；手机端按 dir 合并（merge）或整体覆盖（replace）
    QJsonArray chaptersJson;
    for (const ChapterData &chapter : picked) {
        QJsonArray pages;
        for (const QString &page : chapter.pages)
            pages.append(page);
        QJsonObject obj;
        obj.insert(QStringLiteral("number"), chapter.number);
        obj.insert(QStringLiteral("name"), chapter.name);
        obj.insert(QStringLiteral("label"), chapter.label);
        obj.insert(QStringLiteral("dir"), chapter.dir);
        obj.insert(QStringLiteral("pages"), pages);
        chaptersJson.append(obj);
    }
    QJsonObject chapterDoc;
    chapterDoc.insert(QStringLiteral("version"), 1);
    chapterDoc.insert(QStringLiteral("chapters"), chaptersJson);
    const QByteArray chapterBytes = QJsonDocument(chapterDoc).toJson(QJsonDocument::Compact);

    // 总索引：只放这一部漫画，手机端按 dir 合并，不会顶掉别的漫画
    QJsonObject comicEntry;
    comicEntry.insert(QStringLiteral("title"), comicTitle);
    if (!comicSubtitle.isEmpty())
        comicEntry.insert(QStringLiteral("subtitle"), comicSubtitle);
    comicEntry.insert(QStringLiteral("dir"), comicDir);
    if (!coverName.isEmpty())
        comicEntry.insert(QStringLiteral("cover"), coverName);
    comicEntry.insert(QStringLiteral("chapters"), chapterIndexName);
    QJsonArray comicsJson;
    comicsJson.append(comicEntry);
    QJsonObject rootDoc;
    rootDoc.insert(QStringLiteral("version"), 1);
    rootDoc.insert(QStringLiteral("comics"), comicsJson);
    const QByteArray rootBytes = QJsonDocument(rootDoc).toJson(QJsonDocument::Compact);

    // 总索引文件名：手机端已有时沿用它的，这里挑包含当前漫画的那个文件
    const QFileInfoList rootIndexes = rootDir.entryInfoList(
        QStringList() << QStringLiteral("*%1").arg(QLatin1String(kComicIndexSuffix)),
        QDir::Files | QDir::Readable, QDir::Time);
    QString rootIndexName;
    for (const QFileInfo &info : rootIndexes) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        const QJsonArray comics = doc.object().value(QStringLiteral("comics")).toArray();
        for (const QJsonValue &value : comics) {
            if (value.toObject().value(QStringLiteral("dir")).toString() == comicDir) {
                rootIndexName = info.fileName();
                break;
            }
        }
        if (!rootIndexName.isEmpty())
            break;
    }
    if (rootIndexName.isEmpty() && !rootIndexes.isEmpty())
        rootIndexName = rootIndexes.first().fileName();
    if (rootIndexName.isEmpty())
        rootIndexName = QStringLiteral("merged.comicindex.private");

    QHash<QString, QByteArray> extras;
    extras.insert(rootIndexName, rootBytes);
    extras.insert(comicDir + QLatin1Char('/') + chapterIndexName, chapterBytes);

    packageAndSync(comicRoot, files, extras, mode, statusText,
                   prepareOnly, title.isEmpty() ? comicTitle : title);
    return true;
}

void ComicLibrary::packageAndSync(const QString &comicRoot, const QStringList &files,
                                  const QHash<QString, QByteArray> &extraFiles, const QString &mode,
                                  const QString &statusText, bool prepareOnly,
                                  const QString &title)
{
    const QString tempDir = m_appDataRoot + QStringLiteral("/temp");
    QDir().mkpath(tempDir);
    const QString zipPath = tempDir + QStringLiteral("/comic-sync-%1.zip")
                                          .arg(QDateTime::currentMSecsSinceEpoch());
    if (prepareOnly) {
        m_preparing = true;
        m_preparedReady = false;
        m_preparedZip = zipPath;
        m_preparedMode = mode;
        m_preparedTitle = title;
    } else {
        m_pendingZip = zipPath;
        m_sendComicTitle = title;
        m_syncing = true;
        emit syncingChanged();
    }
    m_packaging = true;
    m_packageProgress = 0;
    m_syncStatus = statusText;
    emit packagingChanged();
    emit packageProgressChanged();
    emit syncStatusChanged();

    auto packageFuture = QtConcurrent::run(
        [this, comicRoot, zipPath, files, extraFiles, mode, statusText, prepareOnly, title]() {
        bool ok = true;

        // 按文件总大小估算进度；图片体积相对均匀，比只按文件个数更平滑
        qint64 totalBytes = 0;
        for (const QString &relative : files)
            totalBytes += QFileInfo(QDir(comicRoot).filePath(relative)).size();
        for (auto it = extraFiles.cbegin(); it != extraFiles.cend(); ++it)
            totalBytes += it.value().size();

        qint64 doneBytes = 0;
        int doneFiles = 0;
        int lastPercent = -1;
        auto reportProgress = [&]() {
            const int percent = totalBytes > 0
                ? int(qMin<qint64>(100, doneBytes * 100 / totalBytes))
                : (files.isEmpty() ? 100 : int(qMin(100, doneFiles * 100 / files.size())));
            if (percent <= lastPercent)
                return;
            lastPercent = percent;
            QMetaObject::invokeMethod(
                this,
                [this, percent, statusText]() {
                    // 打包可能已结束/被下一部覆盖，过期的进度事件直接丢掉
                    if (!m_packaging)
                        return;
                    m_packageProgress = percent;
                    m_syncStatus = QStringLiteral("%1 %2%").arg(statusText).arg(percent);
                    emit packageProgressChanged();
                    emit syncStatusChanged();
                },
                Qt::QueuedConnection);
        };

        {
            QZipWriter writer(zipPath);
            writer.setCompressionPolicy(QZipWriter::NeverCompress);
            for (const QString &relative : files) {
                QFile file(QDir(comicRoot).filePath(relative));
                if (!file.open(QIODevice::ReadOnly)) {
                    ok = false;
                    break;
                }
                const qint64 fileBytes = file.size();
                writer.addFile(relative, &file);
                doneBytes += fileBytes;
                ++doneFiles;
                reportProgress();
            }
            // 索引 JSON 只存在于内存里，直接写进包（覆盖上面可能已加入的同名文件）
            if (ok) {
                for (auto it = extraFiles.cbegin(); it != extraFiles.cend(); ++it) {
                    writer.addFile(it.key(), it.value());
                    doneBytes += it.value().size();
                    reportProgress();
                }
            }
            writer.close();
            if (writer.status() != QZipWriter::NoError)
                ok = false;
        }
        if (ok && !QFileInfo::exists(zipPath))
            ok = false;

        QMetaObject::invokeMethod(
            this,
            [this, ok, zipPath, mode, prepareOnly, title]() {
                if (prepareOnly) {
                    // 后台预打包：成功就留着等当前一部发完；失败只跳过这一部，不影响当前传输
                    if (!ok || !m_batchSync) {
                        QFile::remove(zipPath);
                        if (m_preparedZip == zipPath) {
                            m_preparedZip.clear();
                            m_preparedMode.clear();
                            m_preparedTitle.clear();
                            m_preparedReady = false;
                        }
                        m_preparing = false;
                        if (m_sendNextWhenPrepared) {
                            m_sendNextWhenPrepared = false;
                            sendNextComicInBatch();
                        }
                        return;
                    }
                    m_preparing = false;
                    m_preparedReady = true;
                    m_packaging = false;
                    m_packageProgress = 100;
                    m_syncStatus =
                        m_sendComicTitle.isEmpty()
                            ? QStringLiteral("《%1》已打包，准备发送…").arg(title)
                            : QStringLiteral("《%1》已打包，等当前一部发送完成…").arg(title);
                    emit packagingChanged();
                    emit packageProgressChanged();
                    emit syncStatusChanged();
                    if (m_sendNextWhenPrepared) {
                        m_sendNextWhenPrepared = false;
                        sendNextComicInBatch();
                    }
                    return;
                }

                if (!ok) {
                    QFile::remove(zipPath);
                    m_pendingZip.clear();
                    m_batchSync = false;
                    m_syncQueue.clear();
                    m_syncing = false;
                    m_packaging = false;
                    m_packageProgress = 0;
                    m_syncStatus = QStringLiteral("漫画打包失败");
                    emit syncingChanged();
                    emit packagingChanged();
                    emit packageProgressChanged();
                    emit syncStatusChanged();
                    setNotice(QStringLiteral("漫画打包失败"));
                    return;
                }
                // 打包完成，但仍保持 syncing=true，直到手机接收/拒绝后才结束
                m_packaging = false;
                m_packageProgress = 100;
                m_packageSent = true;
                m_sendComicTitle = title;
                m_syncStatus = QStringLiteral("等待手机接收…");
                emit packagingChanged();
                emit packageProgressChanged();
                emit syncStatusChanged();
                const int remaining = m_batchSync ? m_syncQueue.size() : 0;
                emit packageReady(zipPath, QStringLiteral("comic-sync.zip"), mode, remaining);
                // 发送当前这一部的同时，把队列里的下一部先打好
                prepareNextComicInBatch();
            },
            Qt::QueuedConnection);
    });
    Q_UNUSED(packageFuture)
}

void ComicLibrary::onTransferDone()
{
    // 只处理我们这张漫画包（图片/视频走同一个 sendFinished，不走这里）
    if (!m_packageSent || !m_syncing)
        return;
    m_syncStatus = QStringLiteral("传输完成，手机正在解压导入…");
    emit syncStatusChanged();
}

void ComicLibrary::finishSync(bool ok, const QString &message)
{
    // 共用的 sendFinished 也会收到图片/视频发送结果，只有漫画包已经在发送时才处理
    if (!m_packageSent)
        return;
    if (!m_pendingZip.isEmpty())
        QFile::remove(m_pendingZip);
    m_pendingZip.clear();
    m_packageSent = false;
    m_sendComicTitle.clear();

    if (ok) {
        ++m_syncQueueDone;
        if (m_batchSync) {
            // 整库同步：发完当前这部，接着发已预打包的下一部（若还在打包就等它）
            m_syncStatus = QStringLiteral("已同步 %1/%2 部，继续下一部…")
                               .arg(m_syncQueueDone)
                               .arg(m_syncQueueTotal);
            emit syncStatusChanged();
            sendNextComicInBatch();
            return;
        }
        m_syncing = false;
        m_syncStatus = QStringLiteral("已同步到手机");
        emit syncingChanged();
        emit syncStatusChanged();
        return;
    }

    // 失败：整库同步不再继续，避免一路失败刷屏
    m_batchSync = false;
    m_syncQueue.clear();
    m_sendNextWhenPrepared = false;
    if (m_preparedReady && !m_preparedZip.isEmpty())
        QFile::remove(m_preparedZip);
    m_preparedReady = false;
    m_preparedZip.clear();
    m_preparedMode.clear();
    m_preparedTitle.clear();
    m_preparedIndex = -1;
    // 后台可能还有打包线程在写，交给它的完成回调清理
    m_packaging = false;
    m_packageProgress = 0;
    m_syncing = false;
    m_syncStatus = QStringLiteral("同步失败：%1").arg(message);
    emit syncingChanged();
    emit packagingChanged();
    emit packageProgressChanged();
    emit syncStatusChanged();
    setNotice(QStringLiteral("同步失败：%1").arg(message));
}

} // namespace album
