#include "vaultlistmodel.h"

#include "core/namingrule.h"

#include <QDateTime>
#include <QLocale>

namespace album {

namespace {

QString humanSize(qint64 bytes)
{
    if (bytes < 1024)
        return QString::number(bytes) + QStringLiteral(" B");
    const double kb = bytes / 1024.0;
    if (kb < 1024.0)
        return QString::number(kb, 'f', kb < 10 ? 1 : 0) + QStringLiteral(" KB");
    const double mb = kb / 1024.0;
    if (mb < 1024.0)
        return QString::number(mb, 'f', mb < 10 ? 1 : 0) + QStringLiteral(" MB");
    return QString::number(mb / 1024.0, 'f', 2) + QStringLiteral(" GB");
}

} // namespace

VaultListModel::VaultListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int VaultListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_rows.size();
}

QVariant VaultListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return QVariant();

    const PrivateFile &f = m_rows.at(index.row());
    switch (role) {
    case IdRole:         return f.id;
    case NameRole:       return f.originName;
    case TypeRole:       return f.type;
    case SizeRole:       return humanSize(f.size);
    case DurationRole:   return f.durationMs > 0 ? f.durationMs / 1000 : 0;
    case ThumbRole:
        // 带一个 hasThumb 的版本号，避免生成前后 QML 读到旧缓存
        return f.hasThumb ? QStringLiteral("image://thumb/%1?v=%2").arg(f.id).arg(f.mtime)
                          : QString();
    case CheckedRole:    return f.selected;
    case MissingRole:    return f.missing;
    case DirRole:        return f.dir;
    case PathRole:       return f.filePath();
    case DurationMsRole: return f.durationMs;
    case WidthRole:      return f.width;
    case HeightRole:     return f.height;
    case IsAudioRole:    return NamingRule::isAudioName(f.originName);
    case TimeRole:
        return f.createdAt > 0
                   ? QDateTime::fromMSecsSinceEpoch(f.createdAt).toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                   : QString();
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> VaultListModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles.insert(IdRole, "id");
    roles.insert(NameRole, "name");
    roles.insert(TypeRole, "type");
    roles.insert(SizeRole, "sizeText");
    roles.insert(DurationRole, "duration");
    roles.insert(ThumbRole, "thumbUrl");
    roles.insert(CheckedRole, "checked");
    roles.insert(MissingRole, "missing");
    roles.insert(DirRole, "dir");
    roles.insert(PathRole, "path");
    roles.insert(DurationMsRole, "durationMs");
    roles.insert(TimeRole, "timeText");
    roles.insert(WidthRole, "videoWidth");
    roles.insert(HeightRole, "videoHeight");
    roles.insert(IsAudioRole, "isAudio");
    return roles;
}

void VaultListModel::setRecords(const QVector<PrivateFile> &records)
{
    beginResetModel();
    m_rows = records;
    m_idToRow.clear();
    for (int i = 0; i < m_rows.size(); ++i)
        m_idToRow.insert(m_rows.at(i).id, i);
    endResetModel();
}

void VaultListModel::clear()
{
    beginResetModel();
    m_rows.clear();
    m_idToRow.clear();
    endResetModel();
}

void VaultListModel::touchRecord(int id)
{
    const int row = rowForId(id);
    if (row < 0)
        return;
    // 数据由 Vault 在外部更新模型内的副本，这里只需要通知视图刷新
    emit dataChanged(index(row), index(row));
}

void VaultListModel::replaceRecord(const PrivateFile &record)
{
    const int row = rowForId(record.id);
    if (row < 0)
        return;
    m_rows[row] = record;
    emit dataChanged(index(row), index(row));
}

void VaultListModel::removeRecords(const QSet<int> &ids)
{
    if (ids.isEmpty())
        return;

    // 从后往前删，避免行号错位
    for (int row = m_rows.size() - 1; row >= 0; --row) {
        if (!ids.contains(m_rows.at(row).id))
            continue;
        beginRemoveRows(QModelIndex(), row, row);
        m_rows.removeAt(row);
        endRemoveRows();
    }

    m_idToRow.clear();
    for (int i = 0; i < m_rows.size(); ++i)
        m_idToRow.insert(m_rows.at(i).id, i);
}

void VaultListModel::setChecked(int id, bool checked)
{
    const int row = rowForId(id);
    if (row < 0)
        return;
    if (m_rows[row].selected == checked)
        return;
    m_rows[row].selected = checked;
    emit dataChanged(index(row), index(row), {CheckedRole});
}

void VaultListModel::setAllChecked(bool checked)
{
    if (m_rows.isEmpty())
        return;
    for (auto &f : m_rows)
        f.selected = checked;
    emit dataChanged(index(0), index(m_rows.size() - 1), {CheckedRole});
}

int VaultListModel::rowForId(int id) const
{
    return m_idToRow.value(id, -1);
}

const PrivateFile *VaultListModel::recordAt(int row) const
{
    if (row < 0 || row >= m_rows.size())
        return nullptr;
    return &m_rows.at(row);
}

const PrivateFile *VaultListModel::recordForId(int id) const
{
    const int row = rowForId(id);
    return row >= 0 ? &m_rows.at(row) : nullptr;
}

} // namespace album
