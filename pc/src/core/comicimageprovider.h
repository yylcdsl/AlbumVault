#pragma once

#include <QQuickImageProvider>

namespace album {

class ComicLibrary;

// QML 通过 image://comic/<percent-encoded-path> 读取 .image.private。
// QImageReader 打开“按内容判断格式”，不依赖文件后缀。
class ComicImageProvider : public QQuickImageProvider {
public:
    explicit ComicImageProvider(ComicLibrary *library);

    QImage requestImage(const QString &id, QSize *size,
                        const QSize &requestedSize) override;

private:
    // 裁掉页面上下自带的纯黑行。漫画页切片常把黑底间隙留在每页边缘，
    // 两页相接就会叠出一条更宽的黑带，看起来像“分割线”。
    static QImage trimBlackEdges(const QImage &source);

    ComicLibrary *m_library = nullptr;
};

} // namespace album
