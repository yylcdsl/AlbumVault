#pragma once

#include <QString>

namespace album {

// 判断某个目录是否落在云同步客户端的管理范围内。
// 就地改名会触发同步上传，必须提前告警——这是“文件留在原位置”模型下最大的坑。
class SyncFolderDetector {
public:
    // 返回命中的客户端名（如 "OneDrive"）；空字符串表示不是同步目录
    static QString clientForDir(const QString &dirPath);

    // 从一批路径里挑出同步目录，去重后返回
    static QStringList detect(const QStringList &pathList);
};

} // namespace album
