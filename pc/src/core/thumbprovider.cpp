#include "thumbprovider.h"

#include "viewmodel/vault.h"

namespace album {

ThumbProvider::ThumbProvider(Vault *vault)
    : QQuickImageProvider(QQuickImageProvider::Image)
    , m_vault(vault)
{
}

QImage ThumbProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    Q_UNUSED(requestedSize)

    // id 形如 "12?v=<版本>"，? 之后是给 QML 图片缓存用的破缓存参数
    const QString plainId = id.section(QLatin1Char('?'), 0, 0);
    bool ok = false;
    const int recordId = plainId.toInt(&ok);
    if (!ok)
        return QImage();

    const QImage image = m_vault ? m_vault->thumbnailFor(recordId) : QImage();
    if (!image.isNull() && size)
        *size = image.size();
    return image;
}

} // namespace album
