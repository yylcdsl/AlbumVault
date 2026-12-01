#include "namingrule.h"

#include <QFileInfo>
#include <QSet>
#include <QUuid>

namespace album {

const QString NamingRule::SuffixImage = QStringLiteral(".image.private");
const QString NamingRule::SuffixVideo = QStringLiteral(".video.private");
const QString NamingRule::SuffixText  = QStringLiteral(".text.private");
const QString NamingRule::SuffixPdf   = QStringLiteral(".pdf.private");
const QString NamingRule::SuffixMd    = QStringLiteral(".md.private");

namespace {

// 图片：Qt 自带解码器（PNG/JPEG/GIF/BMP 内置，webp/tiff/svg 由 imageformats 插件提供）
const QSet<QString> &imageExts()
{
    static const QSet<QString> s = {
        QStringLiteral("jpg"),  QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("gif"),  QStringLiteral("bmp"),  QStringLiteral("webp"),
        QStringLiteral("tif"),  QStringLiteral("tiff"), QStringLiteral("ico"),
        QStringLiteral("svg"),  QStringLiteral("heic"), QStringLiteral("avif"),
        QStringLiteral("jfif"),
    };
    return s;
}

// 视频：交给 Qt Multimedia(FFmpeg) 播放，扩展名只用于“判定类型”
const QSet<QString> &videoExts()
{
    static const QSet<QString> s = {
        QStringLiteral("mp4"),  QStringLiteral("mkv"),  QStringLiteral("avi"),
        QStringLiteral("mov"),  QStringLiteral("wmv"),  QStringLiteral("flv"),
        QStringLiteral("webm"), QStringLiteral("m4v"),  QStringLiteral("mpg"),
        QStringLiteral("mpeg"), QStringLiteral("ts"),   QStringLiteral("3gp"),
        QStringLiteral("rmvb"), QStringLiteral("rm"),
    };
    return s;
}

// 音频：与视频同属 TypeVideo，共用导入/改名/同步链路；播放走独立音频页
const QSet<QString> &audioExts()
{
    static const QSet<QString> s = {
        QStringLiteral("mp3"),  QStringLiteral("m4a"),  QStringLiteral("aac"),
        QStringLiteral("flac"), QStringLiteral("wav"),  QStringLiteral("ogg"),
        QStringLiteral("opus"), QStringLiteral("amr"),  QStringLiteral("wma"),
        QStringLiteral("aiff"), QStringLiteral("aif"),  QStringLiteral("ape"),
        QStringLiteral("mid"),  QStringLiteral("midi"),
    };
    return s;
}

// 文档：只收能预览的，避免导进来打不开干瞪眼
const QSet<QString> &docExts()
{
    static const QSet<QString> s = {
        QStringLiteral("txt"), QStringLiteral("md"),   QStringLiteral("pdf"),
        QStringLiteral("log"), QStringLiteral("csv"),  QStringLiteral("json"),
        QStringLiteral("xml"), QStringLiteral("ini"),  QStringLiteral("conf"),
    };
    return s;
}

// 取“私有后缀之前的最后一段扩展名”。
// 例如 foo.bar.image.private 的私有后缀是 .image.private（前两段），
// 对 .text.private 这种带类型的，还要再往里看一层原始扩展名。
QString innerExtension(const QString &fileName, const QString &privateSuffix)
{
    QString stem = fileName;
    if (stem.endsWith(privateSuffix, Qt::CaseInsensitive))
        stem.chop(privateSuffix.size());
    return QFileInfo(stem).suffix().toLower();
}

} // namespace

bool NamingRule::isPrivateName(const QString &fileName)
{
    return typeForPrivateName(fileName) != TypeUnknown;
}

int NamingRule::typeForPrivateName(const QString &fileName)
{
    const QString lower = fileName.toLower();
    if (lower.endsWith(SuffixImage))
        return TypeImage;
    if (lower.endsWith(SuffixVideo))
        return TypeVideo;
    if (lower.endsWith(SuffixText) || lower.endsWith(SuffixPdf) || lower.endsWith(SuffixMd))
        return TypeDoc;
    return TypeUnknown;
}

int NamingRule::detectSourceType(const QString &fileName)
{
    const QString ext = QFileInfo(fileName).suffix().toLower();
    if (ext.isEmpty())
        return TypeUnknown;
    if (imageExts().contains(ext))
        return TypeImage;
    if (videoExts().contains(ext) || audioExts().contains(ext))
        return TypeVideo;
    if (docExts().contains(ext))
        return TypeDoc;
    return TypeUnknown;
}

bool NamingRule::isAudioName(const QString &fileName)
{
    const QString ext = QFileInfo(fileName).suffix().toLower();
    return !ext.isEmpty() && audioExts().contains(ext);
}

QString NamingRule::makeBlobName(int type, const QString &originName)
{
    const QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    switch (type) {
    case TypeImage:
        return uuid + SuffixImage;
    case TypeVideo:
        return uuid + SuffixVideo;
    case TypeDoc: {
        // 文档按原扩展名细分，便于反推类型与给列表配图标
        const QString ext = QFileInfo(originName).suffix().toLower();
        if (ext == QLatin1String("pdf"))
            return uuid + SuffixPdf;
        if (ext == QLatin1String("md"))
            return uuid + SuffixMd;
        return uuid + SuffixText;
    }
    default:
        return QString();
    }
}

QString NamingRule::typeLabel(int type)
{
    switch (type) {
    case TypeImage: return QStringLiteral("图片");
    case TypeVideo: return QStringLiteral("视频");
    case TypeDoc:   return QStringLiteral("文档");
    default:        return QStringLiteral("未知");
    }
}

QStringList NamingRule::supportedExtensions()
{
    QStringList all;
    for (const QString &e : imageExts()) all << e;
    for (const QString &e : videoExts()) all << e;
    for (const QString &e : audioExts()) all << e;
    for (const QString &e : docExts())   all << e;
    all.sort();
    return all;
}

} // namespace album
