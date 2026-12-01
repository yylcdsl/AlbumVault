#pragma once

#include <QString>
#include <QStringList>

namespace album {

// 命名规则：与 Android 版保持一致，靠后缀区分类型。
//   图片 -> .image.private
//   视频 -> .video.private
//   文本类 -> .text.private / .pdf.private / .md.private
class NamingRule {
public:
    enum Type { TypeUnknown = 0, TypeImage = 1, TypeVideo = 2, TypeDoc = 3 };

    static const QString SuffixImage;   // .image.private
    static const QString SuffixVideo;   // .video.private
    static const QString SuffixText;    // .text.private
    static const QString SuffixPdf;     // .pdf.private
    static const QString SuffixMd;      // .md.private

    // 是否已经是私密文件名（六个后缀任一）
    static bool isPrivateName(const QString &fileName);

    // 由私密文件名反推类型，0 表示不是私密文件
    static int typeForPrivateName(const QString &fileName);

    // 由“原始文件名”判断导入类型（按扩展名），0 表示不支持
    static int detectSourceType(const QString &fileName);

    // 是否是音频文件（音频在数据层归入视频类型，共用 .video.private 与传输协议 2）
    static bool isAudioName(const QString &fileName);

    // 生成新的私密文件名：UUID + 类型后缀
    static QString makeBlobName(int type, const QString &originName);

    // 类型对应的展示名
    static QString typeLabel(int type);

    // 支持的源文件扩展名（小写、不带点）
    static QStringList supportedExtensions();
};

} // namespace album
