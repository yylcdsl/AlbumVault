#pragma once

#include <QImage>
#include <QString>

namespace album {

// 缩略图生成与缓存。
// 约定：缓存文件按 blobName 的 uuid 前缀命名，*.webp，最长边 256。
// 生成在后台线程（QImageReader 可线程安全使用），读取在主线程。
class ThumbnailService {
public:
    explicit ThumbnailService(const QString &cacheDir);

    // 用 QImageReader 读原图并缩放到最长边 maxSide，返回空图表示失败
    static QImage makeImageThumb(const QString &sourcePath, int maxSide = 256);

    // 把 QImage 存成 webp（cacheDir 由构造传入）
    bool saveThumb(const QString &cachePath, const QImage &image) const;

    bool removeThumb(const QString &cachePath) const;
    void clearCache() const;

    QString cacheDir() const { return m_cacheDir; }

    static int maxSide() { return 256; }
    static const char *format() { return "WEBP"; }
    static int quality() { return 80; }

private:
    QString m_cacheDir;
};

} // namespace album
