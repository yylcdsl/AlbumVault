#pragma once

#include <QString>
#include <QMetaType>

namespace album {

// 一条私密文件记录。
// 关键点：文件内容留在原目录，只把文件名改成 UUID+类型后缀，
// 因此 dir 不变、blobName 是改名后的文件名、originName 是显示名/还原名。
struct PrivateFile {
    int     id       = -1;      // 主键
    QString blobName;           // 改名后的文件名，如 3f9c...a1.image.private
    QString dir;                // 所在目录（导入后不变，Windows 下用 / 分隔）
    int     type     = 0;       // 1=图片 2=视频 3=文档
    int     status   = 1;       // 1=有效 0=回收站
    QString originName;         // 原文件名 = 显示名 = 还原名（唯一的原名来源）
    qint64  size     = 0;       // 字节
    qint64  mtime    = 0;       // 毫秒时间戳
    int     durationMs = 0;     // 视频时长
    int     width    = 0;
    int     height   = 0;
    bool    hasThumb = false;
    bool    missing  = false;   // 自检发现文件不在原位置
    bool    selected = false;   // 仅 UI 态，不落库
    qint64  createdAt = 0;
    qint64  deletedAt = 0;

    // 当前物理路径（改名后的密文名）
    QString filePath() const { return dir + QLatin1Char('/') + blobName; }
    // 还原后的路径
    QString restorePath() const { return dir + QLatin1Char('/') + originName; }
    bool isValid() const { return id > 0; }
};

} // namespace album

Q_DECLARE_METATYPE(album::PrivateFile)
