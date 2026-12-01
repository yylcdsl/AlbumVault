#include "thumbnailservice.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QImageReader>
#include <QImageWriter>

namespace album {

ThumbnailService::ThumbnailService(const QString &cacheDir)
    : m_cacheDir(cacheDir)
{
}

QImage ThumbnailService::makeImageThumb(const QString &sourcePath, int maxSide)
{
    QImageReader reader(sourcePath);
    reader.setAutoTransform(true);   // 尊重 EXIF 方向
    if (!reader.canRead())
        return QImage();

    const QSize src = reader.size();
    if (src.isValid() && (src.width() > maxSide || src.height() > maxSide)) {
        // 让解码器直接按缩小尺寸解码（JPEG 可用 DCT 缩放，省内存也快）
        QSize target = src;
        target.scale(maxSide, maxSide, Qt::KeepAspectRatio);
        reader.setScaledSize(target);
    }

    QImage image = reader.read();
    if (image.isNull())
        return QImage();
    if (image.width() > maxSide || image.height() > maxSide)
        image = image.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

bool ThumbnailService::saveThumb(const QString &cachePath, const QImage &image) const
{
    if (image.isNull())
        return false;
    QDir().mkpath(m_cacheDir);

    QImageWriter writer(cachePath, QByteArray(ThumbnailService::format()));
    writer.setQuality(quality());
    return writer.write(image);
}

bool ThumbnailService::removeThumb(const QString &cachePath) const
{
    return QFile::remove(cachePath);
}

void ThumbnailService::clearCache() const
{
    QDir dir(m_cacheDir);
    if (!dir.exists())
        return;
    QDirIterator it(m_cacheDir, QDir::Files, QDirIterator::NoIteratorFlags);
    while (it.hasNext())
        QFile::remove(it.next());
}

} // namespace album
