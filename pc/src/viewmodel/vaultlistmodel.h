#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QVector>

#include "data/privatefile.h"

namespace album {

// 列表模型：网格与列表共用一份数据，只靠不同的 delegate 呈现。
class VaultListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        NameRole,        // 显示名（= 原文件名）
        TypeRole,
        SizeRole,        // 已格式化的可读大小
        DurationRole,    // 视频时长，秒
        ThumbRole,       // 缩略图 URL（无缩略图时为空）
        CheckedRole,
        MissingRole,
        DirRole,
        PathRole,
        DurationMsRole,
        TimeRole,        // 导入时间，可读字符串
        WidthRole,       // 视频分辨率宽（未知为 0）
        HeightRole,      // 视频分辨率高（未知为 0）
        IsAudioRole      // 视频类型里的音频文件
    };

    explicit VaultListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRecords(const QVector<PrivateFile> &records);
    void clear();

    // 单条更新（改名、缩略图生成完成、自检置位等）
    void touchRecord(int id);
    // 用新数据整体替换某一行
    void replaceRecord(const PrivateFile &record);
    // 删除若干条
    void removeRecords(const QSet<int> &ids);
    // 勾选态变化
    void setChecked(int id, bool checked);
    void setAllChecked(bool checked);

    int rowForId(int id) const;
    const PrivateFile *recordAt(int row) const;
    const PrivateFile *recordForId(int id) const;
    QVector<PrivateFile> records() const { return m_rows; }

private:
    QVector<PrivateFile> m_rows;
    QHash<int, int> m_idToRow;
};

} // namespace album
