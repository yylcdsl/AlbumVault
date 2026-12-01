#pragma once

#include <QQuickImageProvider>
#include <QString>

namespace album {
class Vault;
}

namespace album {

// QML 里用 image://thumb/<id> 取缩略图。
// 缩略图在导入时已经生成并落盘，这里只负责读 + 内存 LRU，因此同步实现即可。
class ThumbProvider : public QQuickImageProvider {
public:
    explicit ThumbProvider(Vault *vault);

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

private:
    Vault *m_vault;
};

} // namespace album
