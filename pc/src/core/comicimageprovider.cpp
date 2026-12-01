#include "comicimageprovider.h"

#include "comiclibrary.h"

#include <QImageReader>
#include <QSize>
#include <QUrl>

namespace {

constexpr int kBlackThreshold = 40;   // 三通道都低于这个值算“黑”
constexpr int kMaxTrimPercent = 20;   // 每侧最多裁 20% 高度，避免把画面当黑边

// 整行都接近纯黑才算黑边；有任何一列有内容就不算
bool rowAllBlack(const QImage &image, int y)
{
    const int width = image.width();
    const int step = qMax(1, width / 96);
    for (int x = 0; x < width; x += step) {
        const QRgb c = image.pixel(x, y);
        if (qRed(c) > kBlackThreshold || qGreen(c) > kBlackThreshold
            || qBlue(c) > kBlackThreshold)
            return false;
    }
    return true;
}

} // namespace

namespace album {

ComicImageProvider::ComicImageProvider(ComicLibrary *library)
    : QQuickImageProvider(QQuickImageProvider::Image), m_library(library)
{
}

QImage ComicImageProvider::trimBlackEdges(const QImage &source)
{
    if (source.isNull() || source.height() < 32)
        return source;

    const int limit = qMax(1, source.height() * kMaxTrimPercent / 100);
    int top = 0;
    while (top < limit && rowAllBlack(source, top))
        ++top;
    int bottom = 0;
    while (bottom < limit && rowAllBlack(source, source.height() - 1 - bottom))
        ++bottom;

    if (top == 0 && bottom == 0)
        return source;

    const int keep = source.height() - top - bottom;
    // 裁完只剩不到四分之一：多半本来就是整页黑底，别动
    if (keep < source.height() / 4)
        return source;

    return source.copy(0, top, source.width(), keep);
}

QImage ComicImageProvider::requestImage(const QString &id, QSize *size,
                                        const QSize &requestedSize)
{
    if (size)
        *size = QSize();
    if (!m_library)
        return QImage();

    const QString path = QUrl::fromPercentEncoding(id.toUtf8());
    if (path.isEmpty() || !m_library->isUnderRoot(path))
        return QImage();

    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);

    const QSize original = reader.size();
    if (!original.isValid())
        return QImage();

    int targetWidth = requestedSize.width();
    int targetHeight = requestedSize.height();
    if (targetWidth > 0 && targetHeight <= 0)
        targetHeight = qMax(1, original.height() * targetWidth / original.width());
    if (targetHeight > 0 && targetWidth <= 0)
        targetWidth = qMax(1, original.width() * targetHeight / original.height());

    // 先按请求尺寸解码（缩略图直接解到小尺寸，省内存），再在黑边判断上裁切：
    // 黑边是纯色，缩略图上照样能判断准确
    if (targetWidth > 0 && targetHeight > 0) {
        const QSize scaled =
            original.scaled(QSize(targetWidth, targetHeight), Qt::KeepAspectRatio);
        if (scaled.width() < original.width())
            reader.setScaledSize(scaled);
    }

    QImage image = reader.read();
    if (image.isNull())
        return QImage();

    image = trimBlackEdges(image);

    if (size)
        *size = image.size();

    return image;
}

} // namespace album
