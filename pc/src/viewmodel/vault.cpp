#include "viewmodel/vault.h"

#include "core/mediaprobe.h"
#include "core/syncfolderdetector.h"
#include "core/thumbprovider.h"
#include "core/vaultmanager.h"
#include "data/database.h"
#include "data/privatefiledao.h"
#include "viewmodel/vaultlistmodel.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImageWriter>
#include <QJsonDocument>
#include <QPair>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTextDocument>
#include <QTimer>
#include <QtConcurrent>

#include <algorithm>
#include <functional>
#include <memory>

namespace album {

namespace {

// 目标文件已存在时，生成 "名字 (1).后缀" 这样的安全替代名（不覆盖用户任何文件）
QString uniqueTargetPath(const QString &desired)
{
    if (!QFileInfo::exists(desired))
        return desired;

    const QFileInfo fi(desired);
    const QString dir = fi.absolutePath();
    const QString base = fi.completeBaseName();
    const QString suffix = fi.suffix();
    for (int i = 1; i < 1000; ++i) {
        const QString candidate =
            dir + QLatin1Char('/') + base + QStringLiteral(" (%1)").arg(i)
            + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
        if (!QFileInfo::exists(candidate))
            return candidate;
    }
    return desired;
}

// 把 src 目录里的内容并入 dst；目标同名文件不覆盖，失败时保留源文件
bool moveDirectoryContents(const QString &srcPath, const QString &dstPath)
{
    if (!QDir().mkpath(dstPath))
        return false;
    QDir srcDir(srcPath);
    const QFileInfoList entries = srcDir.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    bool ok = true;
    for (const QFileInfo &fi : entries) {
        const QString target = dstPath + QLatin1Char('/') + fi.fileName();
        if (fi.isDir()) {
            if (QFileInfo::exists(target)) {
                if (!moveDirectoryContents(fi.absoluteFilePath(), target))
                    ok = false;
            } else if (!QDir().rename(fi.absoluteFilePath(), target)) {
                if (!moveDirectoryContents(fi.absoluteFilePath(), target))
                    ok = false;
            }
        } else {
            if (QFileInfo::exists(target)) {
                // .nomedia 只是隐藏标记，重复时丢掉源文件即可
                if (fi.fileName() == QStringLiteral(".nomedia") && fi.size() == 0) {
                    QFile::remove(fi.absoluteFilePath());
                    continue;
                }
                ok = false;   // 不覆盖已有文件，留给用户手动处理
                continue;
            }
            if (!QFile::rename(fi.absoluteFilePath(), target))
                ok = false;
        }
    }
    if (ok)
        QDir().rmdir(srcPath);   // 只在已经搬空时删除旧目录
    return ok;
}

QString humanSize(qint64 bytes)
{
    if (bytes < 1024)
        return QString::number(bytes) + QStringLiteral(" B");
    const double kb = bytes / 1024.0;
    if (kb < 1024.0)
        return QString::number(kb, 'f', 1) + QStringLiteral(" KB");
    const double mb = kb / 1024.0;
    if (mb < 1024.0)
        return QString::number(mb, 'f', 1) + QStringLiteral(" MB");
    return QString::number(mb / 1024.0, 'f', 2) + QStringLiteral(" GB");
}

QString typeDirName(int type)
{
    switch (type) {
    case NamingRule::TypeImage:
        return QStringLiteral("图片");
    case NamingRule::TypeVideo:
        return QStringLiteral("视频");
    case NamingRule::TypeDoc:
        return QStringLiteral("文档");
    default:
        return QString();
    }
}

// 同盘优先 rename；跨盘时退化为 copy + remove，失败要清理目标
bool movePrivatePath(const QString &source, const QString &target)
{
    if (QDir::cleanPath(source) == QDir::cleanPath(target))
        return true;
    if (QFileInfo::exists(target))
        return false;
    if (QFile::rename(source, target))
        return true;
    if (QFile::copy(source, target)) {
        if (QFile::remove(source))
            return true;
        QFile::remove(target);
    }
    return false;
}

} // namespace

Vault::Vault(const QString &vaultDir, QObject *parent)
    : QObject(parent)
{
    m_manager = new VaultManager(vaultDir, this);
    m_db = new Database();
    m_thumbs = new ThumbnailService(m_manager->cacheDir());
    m_probe = new MediaProbe(this);
    m_model = new VaultListModel(this);

    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    connect(m_idleTimer, &QTimer::timeout, this, &Vault::lock);

    m_lockTickTimer = new QTimer(this);
    m_lockTickTimer->setInterval(1000);
    connect(m_lockTickTimer, &QTimer::timeout, this, &Vault::lockTick);

    connect(m_probe, &MediaProbe::probed, this, &Vault::onMediaProbed);

    if (QCoreApplication::instance())
        QCoreApplication::instance()->installEventFilter(this);

    m_counts.insert(QStringLiteral("image"), 0);
    m_counts.insert(QStringLiteral("video"), 0);
    m_counts.insert(QStringLiteral("doc"), 0);
    m_counts.insert(QStringLiteral("trash"), 0);
}

Vault::~Vault()
{
    if (QCoreApplication::instance())
        QCoreApplication::instance()->removeEventFilter(this);
    delete m_thumbs;
    delete m_dao;
    delete m_db;
}

bool Vault::initialize(QString *error)
{
    if (!m_manager->initialize(error))
        return false;

    if (!m_db->open(m_manager->dbPath(), error))
        return false;

    m_dao = new PrivateFileDao(m_db->handle());
    // 旧版根目录是 <root>/图片|视频|文档|漫画；启动时一次性下沉到 <root>/导入/，
    // 随后把数据库里的 dir 同步到新位置。失败时文件仍留在旧目录，记录也仍指向旧目录。
    const QString root = privateRoot();
    if (!root.isEmpty()) {
        QString layoutSummary;
        migrateLayoutToImport(root, &layoutSummary);
        QString fileSummary;
        migratePrivateFiles(root, &fileSummary);
    }
    refreshCounts();
    updateStatusText();
    return true;
}

bool Vault::initialized() const
{
    return m_manager && m_manager->hasPassword();
}

QString Vault::libraryPath() const
{
    return m_manager ? m_manager->vaultDir() : QString();
}

QString Vault::privateRoot() const
{
    return m_manager ? m_manager->privateRoot() : QString();
}

QString Vault::importRoot() const
{
    const QString root = privateRoot();
    if (root.isEmpty())
        return QString();
    const QString dir = QDir(root).filePath(QStringLiteral("导入"));
    QDir().mkpath(dir);
    for (const QString &module : {QStringLiteral("图片"), QStringLiteral("视频"),
                                  QStringLiteral("文档"), QStringLiteral("漫画")}) {
        QDir().mkpath(QDir(dir).filePath(module));
    }
    return QDir::cleanPath(dir);
}

QString Vault::exportRoot() const
{
    // 统一出口目录。正常情况下是 <私有根目录>/导出；没配置私有根目录时，
    // 退回库目录，保证旧测试/首次配置前也能完成导出。
    QString base = privateRoot();
    if (base.isEmpty() && m_manager)
        base = m_manager->vaultDir();
    if (base.isEmpty())
        return QString();

    const QString dir = QDir(base).filePath(QStringLiteral("导出"));
    QDir().mkpath(dir);
    // 已有私有根目录升级上来时也补齐模块子目录，打开设置即可看到
    for (const QString &module : {QStringLiteral("图片"), QStringLiteral("视频"),
                                  QStringLiteral("文档"), QStringLiteral("漫画")}) {
        QDir().mkpath(QDir(dir).filePath(module));
    }
    return QDir::cleanPath(dir);
}

QString Vault::exportDirForType(int type) const
{
    const QString base = exportRoot();
    if (base.isEmpty())
        return QString();

    QString module;
    switch (type) {
    case 1: module = QStringLiteral("图片"); break;
    case 2: module = QStringLiteral("视频"); break;
    case 3: module = QStringLiteral("文档"); break;
    default: module = QStringLiteral("其他"); break;
    }
    const QString dir = QDir(base).filePath(module);
    QDir().mkpath(dir);
    return QDir::cleanPath(dir);
}

QString Vault::storageDirForType(int type, const QString &fallback) const
{
    const QString root = privateRoot();
    const QString sub = typeDirName(type);
    if (root.isEmpty() || sub.isEmpty())
        return fallback;
    const QString dir = QDir(root).filePath(QStringLiteral("导入/") + sub);
    QDir().mkpath(dir);
    return dir;
}

int Vault::lockMinutes() const
{
    return m_manager ? m_manager->lockMinutes() : 5;
}

int Vault::lockSecondsLeft() const
{
    if (!m_unlocked || !m_idleTimer->isActive())
        return 0;
    return qMax(0, static_cast<int>(m_idleTimer->remainingTime() / 1000));
}

int Vault::lockoutSecondsLeft() const
{
    return m_manager ? m_manager->lockoutSecondsLeft() : 0;
}

int Vault::passwordLength() const
{
    return m_manager ? m_manager->passwordLength() : 0;
}

// ---------------------------------------------------------------- 口令

bool Vault::setupPassword(const QString &password)
{
    if (!m_manager)
        return false;
    if (password.trimmed().isEmpty()) {
        setNotice(QStringLiteral("口令不能为空"));
        return false;
    }
    QString err;
    if (!m_manager->setPassword(password, &err)) {
        setNotice(err);
        return false;
    }
    m_unlocked = true;
    emit initializedChanged();
    emit unlockedChanged();
    refresh();
    refreshCounts();
    restartSelectionTimer();
    resetIdleTimer();
    return true;
}

bool Vault::unlock(const QString &password)
{
    if (!m_manager || !m_manager->hasPassword())
        return false;

    const int wait = m_manager->lockoutSecondsLeft();
    if (wait > 0) {
        setNotice(QStringLiteral("尝试过于频繁，请 %1 秒后再试").arg(wait));
        return false;
    }

    if (!m_manager->verifyPassword(password)) {
        setNotice(QStringLiteral("口令不正确（连续失败 %1 次）").arg(m_manager->failedCount()));
        return false;
    }

    m_unlocked = true;
    emit unlockedChanged();
    refresh();
    refreshCounts();
    restartSelectionTimer();
    resetIdleTimer();
    return true;
}

bool Vault::changePassword(const QString &oldPassword, const QString &newPassword)
{
    if (!m_manager)
        return false;
    if (newPassword.trimmed().isEmpty()) {
        setNotice(QStringLiteral("新口令不能为空"));
        return false;
    }
    QString err;
    if (!m_manager->changePassword(oldPassword, newPassword, &err)) {
        setNotice(err);
        return false;
    }
    setNotice(QStringLiteral("口令已更新"));
    return true;
}

void Vault::lock()
{
    if (!m_unlocked)
        return;

    m_unlocked = false;
    m_editMode = false;
    m_trashMode = false;
    m_selected.clear();
    m_model->clear();
    m_probe->clear();
    {
        QMutexLocker locker(&m_cacheMutex);
        m_thumbCache.clear();
        m_thumbNames.clear();
    }
    // 清掉 openExternally 留下的明文临时副本
    QDir(m_manager->vaultDir() + QStringLiteral("/temp")).removeRecursively();
    m_idleTimer->stop();
    m_lockTickTimer->stop();
    setNotice(QString());
    emit unlockedChanged();
    emit editModeChanged();
    emit trashModeChanged();
    emit selectionChanged();
}

// ---------------------------------------------------------------- 视图

void Vault::switchType(int type)
{
    if (type != NamingRule::TypeImage && type != NamingRule::TypeVideo
        && type != NamingRule::TypeDoc)
        return;

    if (m_trashMode) {
        m_trashMode = false;
        emit trashModeChanged();
    }
    if (m_currentType == type)
        return;

    m_currentType = type;
    clearSelection();
    emit currentTypeChanged();
    refresh();
}

void Vault::openTrash()
{
    if (m_trashMode)
        return;
    m_trashMode = true;
    clearSelection();
    emit trashModeChanged();
    refresh();
}

void Vault::closeTrash()
{
    if (!m_trashMode)
        return;
    m_trashMode = false;
    clearSelection();
    emit trashModeChanged();
    refresh();
}

void Vault::toggleDisplayMode()
{
    m_displayMode = (m_displayMode == 0) ? 1 : 0;
    emit displayModeChanged();
}

void Vault::enterEditMode()
{
    if (m_editMode)
        return;
    m_editMode = true;
    emit editModeChanged();
}

void Vault::exitEditMode()
{
    if (!m_editMode)
        return;
    m_editMode = false;
    clearSelection();
    emit editModeChanged();
}

void Vault::toggleSelect(int recordId)
{
    if (!m_editMode)
        return;
    const bool nowSelected = !m_selected.contains(recordId);
    if (nowSelected)
        m_selected.insert(recordId);
    else
        m_selected.remove(recordId);

    m_model->setChecked(recordId, nowSelected);
    emit selectionChanged();
}

void Vault::selectAll()
{
    if (!m_editMode)
        return;
    m_selected.clear();
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const PrivateFile *rec = m_model->recordAt(row);
        if (rec)
            m_selected.insert(rec->id);
    }
    m_model->setAllChecked(true);
    emit selectionChanged();
}

void Vault::clearSelection()
{
    if (m_selected.isEmpty() && !m_editMode)
        return;
    m_selected.clear();
    m_model->setAllChecked(false);
    emit selectionChanged();
}

int Vault::singleSelectedId() const
{
    if (m_selected.size() != 1)
        return -1;
    return *m_selected.begin();
}

// ---------------------------------------------------------------- 手动顺序排序

QVector<PrivateFile> Vault::orderByPins(const QStringList &pins, const QVector<PrivateFile> &rows)
{
    if (pins.isEmpty() || rows.size() < 2)
        return rows;
    QHash<QString, int> orderIndex;
    orderIndex.reserve(pins.size());
    for (int i = 0; i < pins.size(); ++i)
        orderIndex.insert(pins.at(i), i);

    QVector<QPair<int, PrivateFile>> orderedRows;
    QVector<PrivateFile> rest;
    rest.reserve(rows.size());
    for (const PrivateFile &rec : rows) {
        const auto it = orderIndex.constFind(rec.originName);
        if (it == orderIndex.constEnd())
            rest << rec;
        else
            orderedRows.append(qMakePair(it.value(), rec));
    }
    if (orderedRows.isEmpty())
        return rows;

    std::sort(orderedRows.begin(), orderedRows.end(),
              [](const QPair<int, PrivateFile> &a, const QPair<int, PrivateFile> &b) {
                  return a.first < b.first;
              });
    QVector<PrivateFile> result;
    result.reserve(rows.size());
    for (const auto &item : orderedRows)
        result << item.second;
    for (const PrivateFile &rec : rest)
        result << rec;
    return result;
}

QString Vault::orderKeyForType(int type)
{
    if (type == NamingRule::TypeVideo)
        return QStringLiteral("order/video");
    if (type == NamingRule::TypeDoc)
        return QStringLiteral("order/doc");
    return QStringLiteral("order/image");
}

QStringList Vault::manualOrder(int type)
{
    QSettings settings;
    return settings.value(orderKeyForType(type)).toStringList();
}

void Vault::setManualOrder(int type, const QStringList &list)
{
    QSettings settings;
    settings.setValue(orderKeyForType(type), list);
}

void Vault::moveSelectedToFront()
{
    if (!m_unlocked || m_selected.isEmpty() || m_trashMode)
        return;
    // 按当前列表顺序取选中项，多选时上面的排前面
    QStringList picked;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const PrivateFile *rec = m_model->recordAt(row);
        if (rec && m_selected.contains(rec->id))
            picked << rec->originName;
    }
    if (picked.isEmpty())
        return;

    // 顺序表里剩下的保持原相对顺序，被选中的整体挪到最前
    QStringList names;
    names.reserve(m_model->rowCount());
    for (int row = 0; row < m_model->rowCount(); ++row) {
        if (const PrivateFile *rec = m_model->recordAt(row))
            names << rec->originName;
    }
    for (const QString &name : picked)
        names.removeAll(name);
    names = picked + names;
    setManualOrder(m_currentType, names);
    refresh();
    setNotice(QStringLiteral("已移到最前 %1 项").arg(picked.size()));
}

void Vault::reorderRow(int from, int to)
{
    if (!m_unlocked || m_trashMode)
        return;
    const int count = m_model->rowCount();
    if (from < 0 || from >= count || to < 0 || to >= count || from == to)
        return;

    QStringList names;
    names.reserve(count);
    for (int row = 0; row < count; ++row) {
        if (const PrivateFile *rec = m_model->recordAt(row))
            names << rec->originName;
    }
    if (names.size() != count)
        return;
    const QString moved = names.takeAt(from);
    names.insert(to, moved);
    setManualOrder(m_currentType, names);
    refresh();
    setNotice(QStringLiteral("已调整顺序"));
}

void Vault::refresh()
{
    if (!m_unlocked || !m_dao)
        return;

    const int status = m_trashMode ? 0 : 1;
    QVector<PrivateFile> rows;
    if (m_trashMode) {
        // 回收站是三类文件混在一起的视图：页签上的数字统计的是图片+视频+文档，
        // 列表也必须把三类都取出来，否则会出现“显示 7 项却只看到 2 个”的情况。
        for (int t = 1; t <= 3; ++t)
            rows += m_dao->fetch(t, status);
        // 按移入回收站的时间倒序，最近删的排最前；老数据没有 deleted_at 时退回导入时间
        std::sort(rows.begin(), rows.end(), [](const PrivateFile &a, const PrivateFile &b) {
            const qint64 ta = a.deletedAt > 0 ? a.deletedAt : a.createdAt;
            const qint64 tb = b.deletedAt > 0 ? b.deletedAt : b.createdAt;
            if (ta != tb)
                return ta > tb;
            return a.id > b.id;
        });
    } else {
        rows = m_dao->fetch(m_currentType, status);
        // 用户手动调整过的顺序优先，没调整过的（新导入）按导入时间倒序排在后面
        rows = orderByPins(manualOrder(m_currentType), rows);
    }

    for (auto &r : rows)
        r.selected = m_selected.contains(r.id);

    // 选中的 id 若已不在当前列表（例如被删掉），顺手清掉
    QSet<int> alive;
    for (const auto &r : rows)
        alive.insert(r.id);
    QSet<int> kept;
    for (int id : m_selected) {
        if (alive.contains(id))
            kept.insert(id);
    }
    m_selected = kept;

    // 供 ImageProvider 的异步线程查（那里不能访问数据库）
    rememberThumbs(rows);
    m_model->setRecords(rows);
    refreshCounts();
    updateStatusText();
    emit selectionChanged();
}

void Vault::refreshCounts()
{
    if (!m_dao)
        return;
    int trash = 0;
    for (int t = 1; t <= 3; ++t)
        trash += m_dao->count(t, 0);

    m_counts.insert(QStringLiteral("image"), m_dao->count(NamingRule::TypeImage, 1));
    m_counts.insert(QStringLiteral("video"), m_dao->count(NamingRule::TypeVideo, 1));
    m_counts.insert(QStringLiteral("doc"),   m_dao->count(NamingRule::TypeDoc, 1));
    m_counts.insert(QStringLiteral("trash"), trash);
    emit countsChanged();
}

void Vault::updateStatusText()
{
    if (m_trashMode) {
        m_statusText = QStringLiteral("回收站 · %1 项").arg(m_counts.value(QStringLiteral("trash")).toInt());
        emit statusChanged();
        return;
    }
    const QString label = NamingRule::typeLabel(m_currentType);
    const int n = m_model->rowCount();
    qint64 bytes = m_dao ? m_dao->totalSize(m_currentType, 1) : 0;
    int missing = 0;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const PrivateFile *rec = m_model->recordAt(row);
        if (rec && rec->missing)
            ++missing;
    }
    m_statusText = QStringLiteral("%1 · %2 项 · %3").arg(label).arg(n).arg(humanSize(bytes));
    if (missing > 0)
        m_statusText += QStringLiteral(" · %1 个离线").arg(missing);
    emit statusChanged();
}

// ---------------------------------------------------------------- 导入

bool Vault::importPaths(const QStringList &paths)
{
    if (!m_unlocked || m_busy || !m_dao)
        return false;

    // 1) 展开：目录递归收集受支持的文件，文件直接进入候选
    QStringList candidates;
    for (const QString &raw : paths) {
        QString path = raw;
        if (path.startsWith(QStringLiteral("file://")))
            path = QUrl(path).toLocalFile();

        const QFileInfo fi(path);
        if (fi.isDir()) {
            QDirIterator it(fi.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                const QString name = QFileInfo(f).fileName();
                if (NamingRule::isPrivateName(name))
                    continue;
                if (NamingRule::detectSourceType(name) == NamingRule::TypeUnknown)
                    continue;
                candidates << f;
            }
        } else if (fi.isFile()) {
            candidates << fi.absoluteFilePath();
        }
    }

    if (candidates.isEmpty()) {
        m_lastImportResult = QVariantMap{
            { QStringLiteral("ok"), 0 },
            { QStringLiteral("failed"), 0 },
            { QStringLiteral("messages"), QStringList{ QStringLiteral("没有可导入的文件") } } };
        emit lastImportResultChanged();
        emit importFinished(0, 0);
        return false;
    }

    setBusy(true);
    clearSelection();

    int okCount = 0;
    QStringList messages;
    QVector<PrivateFile> imported;

    const int total = candidates.size();
    for (int i = 0; i < total; ++i) {
        const QString src = candidates.at(i);
        PrivateFile rec;
        QString error;
        if (importOne(src, &rec, &error)) {
            ++okCount;
            imported.push_back(rec);
        } else {
            messages << QStringLiteral("%1：%2").arg(QFileInfo(src).fileName(), error);
        }
        setProgress(int(100.0 * (i + 1) / total),
                    QStringLiteral("%1 / %2").arg(i + 1).arg(total));
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }

    m_lastImportResult = QVariantMap{
        { QStringLiteral("ok"), okCount },
        { QStringLiteral("failed"), messages.size() },
        { QStringLiteral("messages"), messages } };
    emit lastImportResultChanged();

    setProgress(0, QString());
    setBusy(false);

    refresh();
    refreshCounts();
    emit importFinished(okCount, messages.size());

    // 2) 缩略图/元数据在后台补，别挡住导入完成
    queueThumbnailJobs(imported);
    return okCount > 0;
}

bool Vault::importOne(const QString &sourcePath, PrivateFile *out, QString *error)
{
    const QFileInfo fi(sourcePath);
    const QString name = fi.fileName();

    if (!fi.exists() || !fi.isFile()) {
        if (error) *error = QStringLiteral("文件不存在");
        return false;
    }
    if (NamingRule::isPrivateName(name)) {
        if (error) *error = QStringLiteral("已经是私密文件");
        return false;
    }
    const int type = NamingRule::detectSourceType(name);
    if (type == NamingRule::TypeUnknown) {
        if (error) *error = QStringLiteral("不支持的文件类型");
        return false;
    }

    // 可写性/占用检查：以读写方式试开，随即关闭（不修改内容）
    {
        QFile probe(fi.absoluteFilePath());
        if (!probe.open(QIODevice::ReadWrite)) {
            if (error) *error = QStringLiteral("文件只读或被其他程序占用");
            return false;
        }
        probe.close();
    }

    const QString blob = NamingRule::makeBlobName(type, name);
    if (blob.isEmpty()) {
        if (error) *error = QStringLiteral("生成私密文件名失败");
        return false;
    }
    const QString sourceDir = fi.absolutePath();
    const QString targetInSource = sourceDir + QLatin1Char('/') + blob;

    if (!QFile::rename(fi.absoluteFilePath(), targetInSource)) {
        if (error) *error = QStringLiteral("重命名失败（目录不可写或文件被占用）");
        return false;
    }

    // 已配置私有根目录时，最终落到 <root>/图片|视频|文档/ 下
    const QString finalDir = storageDirForType(type, sourceDir);
    QString finalPath = targetInSource;
    if (QDir::cleanPath(finalDir) != QDir::cleanPath(sourceDir)) {
        finalPath = finalDir + QLatin1Char('/') + blob;
        if (!movePrivatePath(targetInSource, finalPath)) {
            QFile::rename(targetInSource, fi.absoluteFilePath());
            if (error) *error = QStringLiteral("移动到私有根目录失败");
            return false;
        }
    }

    PrivateFile rec;
    rec.blobName   = blob;
    rec.dir        = finalDir;
    rec.type       = type;
    rec.status     = 1;
    rec.originName = name;
    rec.size       = fi.size();
    rec.mtime      = fi.lastModified().toMSecsSinceEpoch();
    rec.createdAt  = QDateTime::currentMSecsSinceEpoch();

    QString dbError;
    if (!m_dao->insert(rec, &dbError)) {
        // 入库失败必须把文件改回去，不能留下“改了名但没记录”的孤儿
        movePrivatePath(finalPath, fi.absoluteFilePath());
        if (error) *error = QStringLiteral("写入索引失败：") + dbError;
        return false;
    }

    if (out) *out = rec;
    return true;
}

int Vault::importVideoFrame(const QImage &image, int videoRecordId, int positionMs)
{
    if (!m_unlocked || m_busy || !m_dao) {
        setNotice(QStringLiteral("相册未解锁或正忙，暂时无法保存截图"));
        return -1;
    }
    if (image.isNull()) {
        setNotice(QStringLiteral("尚未获取到视频画面，请稍后重试"));
        return -1;
    }

    bool ok = false;
    const PrivateFile video = m_dao->fetchById(videoRecordId, &ok);
    if (!ok || video.type != NamingRule::TypeVideo || video.status != 1) {
        setNotice(QStringLiteral("找不到截图对应的视频"));
        return -1;
    }

    QString baseName = QFileInfo(video.originName).completeBaseName().trimmed();
    if (baseName.isEmpty())
        baseName = QStringLiteral("视频");
    const QTime frameTime = QTime(0, 0).addMSecs(qMax(0, positionMs));
    const QString originName = QStringLiteral("%1_截图_%2.png")
                                   .arg(baseName, frameTime.toString(QStringLiteral("HH-mm-ss-zzz")));
    const QString blob = NamingRule::makeBlobName(NamingRule::TypeImage, originName);
    const QString imageDir = storageDirForType(NamingRule::TypeImage, video.dir);
    const QString target = imageDir + QLatin1Char('/') + blob;

    // 显式指定 PNG 编码，直接落为私密文件，不生成带 .png 后缀的临时明文文件。
    QImageWriter writer(target, QByteArrayLiteral("PNG"));
    if (!writer.write(image)) {
        setNotice(QStringLiteral("截图保存失败：") + writer.errorString());
        return -1;
    }

    PrivateFile rec;
    rec.blobName = blob;
    rec.dir = imageDir;
    rec.type = NamingRule::TypeImage;
    rec.status = 1;
    rec.originName = originName;
    rec.size = QFileInfo(target).size();
    rec.mtime = QFileInfo(target).lastModified().toMSecsSinceEpoch();
    rec.createdAt = QDateTime::currentMSecsSinceEpoch();
    rec.width = image.width();
    rec.height = image.height();

    QString dbError;
    if (!m_dao->insert(rec, &dbError)) {
        QFile::remove(target);
        setNotice(QStringLiteral("截图写入索引失败：") + dbError);
        return -1;
    }

    refresh();
    refreshCounts();
    queueThumbnailJobs({ rec });
    return rec.id;
}

bool Vault::importIncoming(const QString &tempPath, const QString &originName, int type,
                           int *recordId, QString *error)
{
    if (!m_unlocked || !m_dao) {
        if (error) *error = QStringLiteral("电脑端相册未解锁");
        return false;
    }
    if (type != NamingRule::TypeImage && type != NamingRule::TypeVideo
        && type != NamingRule::TypeDoc) {
        if (error) *error = QStringLiteral("不支持的文件类型");
        return false;
    }

    const QFileInfo temp(tempPath);
    if (!temp.exists() || !temp.isFile() || temp.size() <= 0) {
        if (error) *error = QStringLiteral("接收到的临时文件不存在或为空");
        return false;
    }

    // 显示名只取 basename：对端传什么都无法写到 inbox/ 之外
    QString name = QFileInfo(originName).fileName().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("未命名");

    const QString blob = NamingRule::makeBlobName(type, name);
    if (blob.isEmpty()) {
        if (error) *error = QStringLiteral("生成私密文件名失败");
        return false;
    }

    const QString sourceDir = temp.absolutePath();
    const QString targetInSource = sourceDir + QLatin1Char('/') + blob;
    if (!QFile::rename(temp.absoluteFilePath(), targetInSource)) {
        if (error) *error = QStringLiteral("临时文件改名失败");
        return false;
    }

    const QString finalDir = storageDirForType(type, sourceDir);
    QString finalPath = targetInSource;
    if (QDir::cleanPath(finalDir) != QDir::cleanPath(sourceDir)) {
        finalPath = finalDir + QLatin1Char('/') + blob;
        if (!movePrivatePath(targetInSource, finalPath)) {
            QFile::rename(targetInSource, temp.absoluteFilePath());
            if (error) *error = QStringLiteral("移动到私有根目录失败");
            return false;
        }
    }

    PrivateFile rec;
    rec.blobName   = blob;
    rec.dir        = finalDir;
    rec.type       = type;
    rec.status     = 1;
    rec.originName = name;
    rec.size       = QFileInfo(finalPath).size();
    rec.mtime      = QDateTime::currentMSecsSinceEpoch();
    rec.createdAt  = rec.mtime;

    QString dbError;
    if (!m_dao->insert(rec, &dbError)) {
        // 入库失败把文件改回 .part，交给调用方删掉，不能留下孤儿文件
        movePrivatePath(finalPath, temp.absoluteFilePath());
        if (error) *error = QStringLiteral("写入索引失败：") + dbError;
        return false;
    }

    if (recordId) *recordId = rec.id;
    refresh();
    refreshCounts();
    queueThumbnailJobs({ rec });
    return true;
}

void Vault::queueThumbnailJobs(const QVector<PrivateFile> &files)
{
    for (const PrivateFile &f : files) {
        if (f.type == NamingRule::TypeImage) {
            generateImageThumbAsync(f);
        } else if (f.type == NamingRule::TypeVideo) {
            // 音频没有视频帧：只探测时长，不生成缩略图，避免白等一帧
            const QString thumbPath = NamingRule::isAudioName(f.originName)
                                          ? QString()
                                          : m_manager->thumbPath(f.blobName);
            // 已有缓存就不必再解一遍
            if (!thumbPath.isEmpty() && QFileInfo::exists(thumbPath)) {
                completeThumb(f.id, true, f.durationMs, f.width, f.height);
                continue;
            }
            m_probe->enqueue(f.id, f.filePath(), thumbPath);
        }
    }
}

void Vault::generateImageThumbAsync(const PrivateFile &file)
{
    const QString cachePath = m_manager->thumbPath(file.blobName);
    if (QFileInfo::exists(cachePath)) {
        completeThumb(file.id, true, 0, 0, 0);
        return;
    }

    const QString src = file.filePath();
    const int recordId = file.id;

    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, recordId]() {
        const bool saved = watcher->result();
        watcher->deleteLater();
        completeThumb(recordId, saved, 0, 0, 0);
    });

    watcher->setFuture(QtConcurrent::run([src, cachePath]() -> bool {
        const QImage image = ThumbnailService::makeImageThumb(src, ThumbnailService::maxSide());
        if (image.isNull())
            return false;
        ThumbnailService service(QFileInfo(cachePath).absolutePath());
        return service.saveThumb(cachePath, image);
    }));
}

void Vault::onMediaProbed(int recordId, int durationMs, int width, int height, bool thumbSaved)
{
    completeThumb(recordId, thumbSaved, durationMs, width, height);
}

void Vault::completeThumb(int recordId, bool hasThumb, int durationMs, int width, int height)
{
    if (!m_dao)
        return;

    bool ok = false;
    PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok)
        return;

    rec.hasThumb = rec.hasThumb || hasThumb;
    if (durationMs > 0)
        rec.durationMs = durationMs;
    if (width > 0) {
        rec.width = width;
        rec.height = height;
    }

    m_dao->updateMeta(rec.id, rec.durationMs, rec.width, rec.height, rec.hasThumb);

    // 只在当前视图里存在时才需要通知模型
    m_model->replaceRecord(rec);
    {
        QMutexLocker locker(&m_cacheMutex);
        m_thumbCache.remove(rec.id);
        if (rec.hasThumb)
            m_thumbNames.insert(rec.id, rec.blobName);
        else
            m_thumbNames.remove(rec.id);
    }
}

QStringList Vault::syncedDirsIn(const QStringList &paths) const
{
    return SyncFolderDetector::detect(paths);
}

// ---------------------------------------------------------------- 导出 / 回收站

QVector<PrivateFile> Vault::selectedRecords() const
{
    QVector<PrivateFile> out;
    if (!m_dao)
        return out;
    for (int id : m_selected) {   // QSet<int> 未有序，这里按 id 排序保证行为稳定
        bool ok = false;
        const PrivateFile rec = m_dao->fetchById(id, &ok);
        if (ok)
            out.push_back(rec);
    }
    std::sort(out.begin(), out.end(), [](const PrivateFile &a, const PrivateFile &b) {
        return a.id < b.id;
    });
    return out;
}

bool Vault::restoreSelected()
{
    if (!m_unlocked || m_busy)
        return false;
    const QVector<PrivateFile> recs = selectedRecords();
    if (recs.isEmpty()) {
        setNotice(QStringLiteral("请先选择要导出的文件"));
        return false;
    }

    const QString exportBase = exportRoot();
    if (exportBase.isEmpty()) {
        setNotice(QStringLiteral("无法确定导出目录，请先配置私有根目录"));
        return false;
    }

    setBusy(true);
    int okCount = 0;
    QStringList fails;
    const int total = recs.size();

    for (int i = 0; i < total; ++i) {
        const PrivateFile &rec = recs.at(i);
        const QString source = rec.filePath();
        const QString exportDir = exportDirForType(rec.type);
        if (exportDir.isEmpty()) {
            fails << rec.originName;
            setProgress(int(100.0 * (i + 1) / total),
                        QStringLiteral("%1 / %2").arg(i + 1).arg(total));
            continue;
        }
        QString exportName = QFileInfo(rec.originName).fileName();
        if (exportName.isEmpty())
            exportName = rec.blobName;
        const QString desired = QDir(exportDir).filePath(exportName);
        const QString target = uniqueTargetPath(desired);

        if (movePrivatePath(source, target)) {
            m_dao->remove(rec.id);
            m_thumbs->removeThumb(m_manager->thumbPath(rec.blobName));
            forgetThumb(rec.id);
            ++okCount;
        } else {
            fails << rec.originName;
        }
        setProgress(int(100.0 * (i + 1) / total),
                    QStringLiteral("%1 / %2").arg(i + 1).arg(total));
    }

    setProgress(0, QString());
    setBusy(false);
    m_selected.clear();
    refresh();
    refreshCounts();

    if (fails.isEmpty())
        setNotice(QStringLiteral("已导出 %1 个文件到 %2（按图片/视频/文档分目录）")
                      .arg(okCount).arg(exportBase));
    else
        setNotice(QStringLiteral("导出 %1 个，失败 %2 个（可能被占用或无权限），目录：%3")
                      .arg(okCount).arg(fails.size()).arg(exportBase));
    return okCount > 0;
}

bool Vault::trashSelected()
{
    if (!m_unlocked || m_busy)
        return false;
    const QVector<PrivateFile> recs = selectedRecords();
    if (recs.isEmpty()) {
        setNotice(QStringLiteral("请先选择文件"));
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const PrivateFile &rec : recs)
        m_dao->setStatus(rec.id, 0, now);

    m_selected.clear();
    refresh();
    refreshCounts();
    setNotice(QStringLiteral("已移入回收站 %1 个").arg(recs.size()));
    return true;
}

bool Vault::restoreFromTrashSelected()
{
    if (!m_unlocked || m_busy)
        return false;
    const QVector<PrivateFile> recs = selectedRecords();
    if (recs.isEmpty()) {
        setNotice(QStringLiteral("请先选择文件"));
        return false;
    }
    for (const PrivateFile &rec : recs)
        m_dao->setStatus(rec.id, 1, 0);

    m_selected.clear();
    refresh();
    refreshCounts();
    setNotice(QStringLiteral("已恢复 %1 个").arg(recs.size()));
    return true;
}

bool Vault::purgeSelected()
{
    if (!m_unlocked || m_busy)
        return false;
    const QVector<PrivateFile> recs = selectedRecords();
    if (recs.isEmpty()) {
        setNotice(QStringLiteral("请先选择文件"));
        return false;
    }

    setBusy(true);
    int okCount = 0;
    for (const PrivateFile &rec : recs) {
        const bool removed = QFile::remove(rec.filePath());
        m_thumbs->removeThumb(m_manager->thumbPath(rec.blobName));
        forgetThumb(rec.id);
        m_dao->remove(rec.id);
        if (removed)
            ++okCount;
    }
    setBusy(false);

    m_selected.clear();
    refresh();
    refreshCounts();
    setNotice(QStringLiteral("已彻底删除 %1 个").arg(okCount));
    return true;
}

bool Vault::purgeAllTrash()
{
    if (!m_unlocked || m_busy || !m_dao)
        return false;

    QVector<PrivateFile> all;
    for (int t = 1; t <= 3; ++t) {
        const QVector<PrivateFile> rows = m_dao->fetch(t, 0);
        all += rows;
    }
    if (all.isEmpty())
        return false;

    setBusy(true);
    for (const PrivateFile &rec : all) {
        QFile::remove(rec.filePath());
        m_thumbs->removeThumb(m_manager->thumbPath(rec.blobName));
        m_dao->remove(rec.id);
    }
    setBusy(false);

    refresh();
    refreshCounts();
    setNotice(QStringLiteral("回收站已清空"));
    return true;
}

bool Vault::renameRecord(int recordId, const QString &newName)
{
    if (!m_unlocked || !m_dao)
        return false;

    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty()) {
        setNotice(QStringLiteral("名称不能为空"));
        return false;
    }

    bool ok = false;
    PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok)
        return false;

    // 与 Android 一致：只改显示名，物理文件名和路径都不动
    const QString oldName = rec.originName;
    rec.originName = trimmed;
    if (!m_dao->updateOriginName(rec.id, rec.originName)) {
        setNotice(QStringLiteral("重命名失败"));
        return false;
    }
    // 手动顺序表按显示名记录，改名后要跟着改，否则会掉到列表末尾
    if (oldName != rec.originName) {
        QStringList order = manualOrder(rec.type);
        const int at = order.indexOf(oldName);
        if (at >= 0) {
            order[at] = rec.originName;
            setManualOrder(rec.type, order);
        }
    }
    m_model->replaceRecord(rec);
    return true;
}

// ---------------------------------------------------------------- 查看

QUrl Vault::fileUrl(int recordId)
{
    if (!m_dao)
        return QUrl();
    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok)
        return QUrl();
    return QUrl::fromLocalFile(rec.filePath());
}

QString Vault::recordPath(int recordId) const
{
    if (!m_dao)
        return QString();
    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    return ok ? rec.filePath() : QString();
}

QVariantList Vault::selectedSendItems()
{
    QVariantList list;
    if (!m_dao)
        return list;
    const QVector<PrivateFile> records = selectedRecords();
    for (const PrivateFile &rec : records) {
        const QString path = rec.filePath();
        if (path.isEmpty() || !QFileInfo::exists(path))
            continue;
        QVariantMap map;
        map.insert(QStringLiteral("path"), path);
        map.insert(QStringLiteral("name"), rec.originName);
        map.insert(QStringLiteral("type"), rec.type);
        list << map;
    }
    return list;
}

QVariantMap Vault::recordInfo(int recordId)
{
    QVariantMap map;
    if (!m_dao)
        return map;
    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok)
        return map;

    map.insert(QStringLiteral("id"), rec.id);
    map.insert(QStringLiteral("name"), rec.originName);
    map.insert(QStringLiteral("type"), rec.type);
    map.insert(QStringLiteral("typeLabel"), NamingRule::typeLabel(rec.type));
    map.insert(QStringLiteral("sizeText"), humanSize(rec.size));
    map.insert(QStringLiteral("dir"), rec.dir);
    map.insert(QStringLiteral("blobName"), rec.blobName);
    map.insert(QStringLiteral("path"), rec.filePath());
    map.insert(QStringLiteral("url"), QUrl::fromLocalFile(rec.filePath()));
    map.insert(QStringLiteral("missing"), rec.missing);
    map.insert(QStringLiteral("isPdf"),
               rec.originName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive));
    map.insert(QStringLiteral("isAudio"), NamingRule::isAudioName(rec.originName));
    map.insert(QStringLiteral("durationMs"), rec.durationMs);
    map.insert(QStringLiteral("width"), rec.width);
    map.insert(QStringLiteral("height"), rec.height);
    map.insert(QStringLiteral("timeText"),
               QDateTime::fromMSecsSinceEpoch(rec.createdAt)
                   .toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    return map;
}

QImage Vault::thumbnailFor(int recordId)
{
    // 注意：QML 的 Image 是 asynchronous:true，ImageProvider 会在异步加载线程里被调用。
    // 那里绝不能碰 QSqlDatabase（连接只能在创建它的线程上用），所以这里只读内存表。
    QString blobName;
    {
        QMutexLocker locker(&m_cacheMutex);
        if (m_thumbCache.contains(recordId))
            return m_thumbCache.value(recordId);
        blobName = m_thumbNames.value(recordId);
    }
    if (blobName.isEmpty() || !m_manager)
        return QImage();

    const QString path = m_manager->thumbPath(blobName);
    QImage image(path);
    if (image.isNull())
        return QImage();

    QMutexLocker locker(&m_cacheMutex);
    if (m_thumbCache.size() > 240)
        m_thumbCache.clear();
    m_thumbCache.insert(recordId, image);
    return image;
}

void Vault::rememberThumbs(const QVector<PrivateFile> &rows)
{
    QMutexLocker locker(&m_cacheMutex);
    m_thumbNames.clear();
    for (const PrivateFile &rec : rows) {
        if (rec.hasThumb)
            m_thumbNames.insert(rec.id, rec.blobName);
    }
}

void Vault::forgetThumb(int recordId)
{
    QMutexLocker locker(&m_cacheMutex);
    m_thumbCache.remove(recordId);
    m_thumbNames.remove(recordId);
}

QString Vault::docHtml(int recordId)
{
    if (!m_dao)
        return QString();
    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok)
        return QString();

    const QString lower = rec.originName.toLower();
    if (lower.endsWith(QStringLiteral(".pdf"))) {
#ifdef ALBUM_HAVE_QTPDF
        // 有 Qt PDF 时由 PdfViewer.qml 渲染，这里不产出 HTML
        return QString();
#else
        return QStringLiteral(
            "<p style='color:#8a8f98'>PDF 预览需要 Qt PDF 模块（当前构建未安装）。<br/>"
            "可以先用“导出”存到 导出 目录，再用系统阅读器打开。</p>");
#endif
    }

    QFile f(rec.filePath());
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("<p style='color:#ff6b6b'>无法读取文件</p>");

    const QString text = QString::fromUtf8(f.readAll());
    f.close();

    if (lower.endsWith(QStringLiteral(".md"))) {
        QTextDocument doc;
        doc.setMarkdown(text);
        return doc.toHtml();
    }

    // 其余按纯文本处理；用等宽字体并保留换行
    return QStringLiteral(
               "<pre style='white-space:pre-wrap;font-family:Consolas,Menlo,monospace;'>")
           + text.toHtmlEscaped() + QStringLiteral("</pre>");
}

QString Vault::docText(int recordId)
{
    if (!m_dao)
        return QString();

    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok || rec.type != NamingRule::TypeDoc
        || !rec.originName.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive))
        return QString();

    QFile file(rec.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        setNotice(QStringLiteral("无法读取文本：") + file.errorString());
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

bool Vault::saveDocText(int recordId, const QString &text)
{
    if (!m_unlocked || !m_dao) {
        setNotice(QStringLiteral("相册未解锁，无法保存"));
        return false;
    }

    bool ok = false;
    PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok || rec.type != NamingRule::TypeDoc
        || !rec.originName.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive)) {
        setNotice(QStringLiteral("只有 TXT 文档支持编辑"));
        return false;
    }

    const QByteArray data = text.toUtf8();
    QSaveFile file(rec.filePath());
    if (!file.open(QIODevice::WriteOnly)) {
        setNotice(QStringLiteral("无法保存文本：") + file.errorString());
        return false;
    }
    if (file.write(data) != data.size() || !file.commit()) {
        setNotice(QStringLiteral("保存文本失败：") + file.errorString());
        return false;
    }

    rec.size = data.size();
    rec.mtime = QFileInfo(rec.filePath()).lastModified().toMSecsSinceEpoch();
    if (!m_dao->updateFileStats(rec.id, rec.size, rec.mtime)) {
        setNotice(QStringLiteral("文本已写入，但文件信息更新失败"));
        return false;
    }

    m_model->replaceRecord(rec);
    refreshCounts();
    setNotice(QStringLiteral("文本已保存"));
    return true;
}

bool Vault::openExternally(int recordId)
{
    if (!m_dao)
        return false;

    bool ok = false;
    const PrivateFile rec = m_dao->fetchById(recordId, &ok);
    if (!ok) {
        setNotice(QStringLiteral("记录不存在"));
        return false;
    }
    if (!QFileInfo::exists(rec.filePath())) {
        setNotice(QStringLiteral("文件已不在原位置，无法打开"));
        return false;
    }

    // .private 后缀没有文件关联，复制一份原名文件到库目录 temp/ 再交给系统程序打开。
    // 这是明文副本，lock() 时整个目录会被删掉。
    QDir tempDir(m_manager->vaultDir() + QStringLiteral("/temp"));
    if (!tempDir.exists() && !tempDir.mkpath(QStringLiteral("."))) {
        setNotice(QStringLiteral("无法创建临时目录"));
        return false;
    }

    const QString target = tempDir.absoluteFilePath(rec.originName);
    if (QFileInfo::exists(target))
        QFile::remove(target);
    if (!QFile::copy(rec.filePath(), target)) {
        setNotice(QStringLiteral("复制到临时目录失败"));
        return false;
    }

    QDesktopServices::openUrl(QUrl::fromLocalFile(target));
    return true;
}

int Vault::neighborId(int recordId, int delta)
{
    const int row = m_model->rowForId(recordId);
    if (row < 0)
        return -1;
    const int target = row + delta;
    const PrivateFile *rec = m_model->recordAt(target);
    return rec ? rec->id : -1;
}

// ---------------------------------------------------------------- 维护

void Vault::startIntegrityCheck()
{
    if (!m_unlocked || !m_dao)
        return;
    m_integrityQueue = m_dao->fetchAll();
    m_integrityIndex = 0;

    auto step = std::make_shared<std::function<void()>>();
    auto totalMissing = std::make_shared<int>(0);
    auto self = this;
    *step = [self, step, totalMissing]() {
        const int batch = 40;
        int processed = 0;
        while (self->m_integrityIndex < self->m_integrityQueue.size() && processed < batch) {
            PrivateFile rec = self->m_integrityQueue.at(self->m_integrityIndex);
            const bool exists = QFileInfo::exists(rec.filePath());
            if (rec.missing != !exists) {
                self->m_dao->updateMissing(rec.id, !exists);
                rec.missing = !exists;
                self->m_model->replaceRecord(rec);
            }
            if (!exists)
                ++(*totalMissing);
            ++self->m_integrityIndex;
            ++processed;
        }

        if (self->m_integrityIndex < self->m_integrityQueue.size()) {
            QTimer::singleShot(0, self, *step);
            return;
        }
        self->updateStatusText();
        self->setNotice(QStringLiteral("完整性检查完成：%1 条记录，%2 个文件不在原位")
                            .arg(self->m_integrityQueue.size())
                            .arg(*totalMissing));
        self->m_integrityQueue.clear();
        self->m_integrityIndex = 0;
    };
    QTimer::singleShot(0, this, *step);
}

int Vault::reindexDirectory(const QString &dir)
{
    if (!m_dao)
        return 0;

    const QString root = dir.startsWith(QStringLiteral("file://"))
                             ? QUrl(dir).toLocalFile()
                             : dir;
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    int created = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo fi(path);
        const QString blob = fi.fileName();
        if (!NamingRule::isPrivateName(blob))
            continue;
        if (m_dao->containsBlob(blob))
            continue;

        PrivateFile rec;
        rec.blobName = blob;
        rec.dir = fi.absolutePath();
        rec.type = NamingRule::typeForPrivateName(blob);
        rec.status = 1;
        // 原名只存在于被丢失的数据库里，这里只能用 UUID 兜底，之后可在列表里改名
        const QString uuid = blob.left(blob.indexOf(QLatin1Char('.')));
        rec.originName = uuid + QStringLiteral("（待命名）");
        rec.size = fi.size();
        rec.mtime = fi.lastModified().toMSecsSinceEpoch();
        rec.createdAt = QDateTime::currentMSecsSinceEpoch();

        if (m_dao->insert(rec))
            ++created;
    }

    if (created > 0) {
        refresh();
        refreshCounts();
        setNotice(QStringLiteral("已从目录重建 %1 条记录（原名不可恢复，可用重命名补回）").arg(created));
    } else {
        setNotice(QStringLiteral("未发现可重建的私密文件"));
    }
    return created;
}

bool Vault::configurePrivateRoot(const QUrl &dir)
{
    if (!m_dao) {
        setNotice(QStringLiteral("相册尚未初始化"));
        return false;
    }

    QString path = dir.isLocalFile() ? dir.toLocalFile() : dir.toString();
    path = path.trimmed();
    if (path.isEmpty()) {
        setNotice(QStringLiteral("请选择私有根目录"));
        return false;
    }
    if (!QDir().mkpath(path)) {
        setNotice(QStringLiteral("无法创建私有根目录：") + path);
        return false;
    }

    // 先整体搬旧版模块目录，再补建新目录；这样常见情况是一次目录 rename，而不是逐文件复制
    QString layoutSummary;
    migrateLayoutToImport(path, &layoutSummary);

    const QStringList subdirs = {
        QStringLiteral("导入"),
        QStringLiteral("导入/图片"), QStringLiteral("导入/视频"),
        QStringLiteral("导入/文档"), QStringLiteral("导入/漫画"),
        QStringLiteral("导出"),
        QStringLiteral("导出/图片"), QStringLiteral("导出/视频"),
        QStringLiteral("导出/文档"), QStringLiteral("导出/漫画")};
    for (const QString &sub : subdirs) {
        if (!QDir().mkpath(QDir(path).filePath(sub))) {
            setNotice(QStringLiteral("无法创建子目录：") + sub);
            return false;
        }
    }

    m_manager->setPrivateRoot(path);
    emit privateRootChanged();

    QString fileSummary;
    migratePrivateFiles(path, &fileSummary);

    QString summary = layoutSummary;
    if (!fileSummary.isEmpty())
        summary += QStringLiteral("；") + fileSummary;
    refresh();
    refreshCounts();
    updateStatusText();
    setNotice(summary);
    return true;
}

bool Vault::migrateLayoutToImport(const QString &rootPath, QString *summary)
{
    const QString root = QDir(rootPath).absolutePath();
    const QString importDir = QDir(root).filePath(QStringLiteral("导入"));
    if (!QDir().mkpath(importDir)) {
        if (summary)
            *summary = QStringLiteral("无法创建导入目录");
        return false;
    }

    // 只搬已知的私密模块，绝不把 导出、.incoming、日志或用户自建目录卷进来
    const QStringList modules = {QStringLiteral("图片"), QStringLiteral("视频"),
                                 QStringLiteral("文档"), QStringLiteral("漫画")};
    int moved = 0;
    int merged = 0;
    int already = 0;
    int failed = 0;
    for (const QString &module : modules) {
        const QString oldDir = QDir(root).filePath(module);
        const QString newDir = QDir(importDir).filePath(module);
        if (!QFileInfo::exists(oldDir)) {
            QDir().mkpath(newDir);
            ++already;
            continue;
        }
        if (!QFileInfo::exists(newDir) && QDir().rename(oldDir, newDir)) {
            ++moved;
            continue;
        }
        // 目标已存在或整体改名失败（目录被占用）时逐项合并，不覆盖同名文件
        if (moveDirectoryContents(oldDir, newDir))
            ++merged;
        else
            ++failed;
    }

    if (summary) {
        *summary = QStringLiteral("导入目录迁移：整目录 %1 个，合并 %2 个，已就位 %3 个，失败 %4 个")
                       .arg(moved).arg(merged).arg(already).arg(failed);
    }
    return failed == 0;
}

bool Vault::migratePrivateFiles(const QString &rootPath, QString *summary)
{
    if (!m_dao)
        return false;

    const QVector<PrivateFile> all = m_dao->fetchAll();
    int moved = 0;
    int already = 0;
    int missing = 0;
    int failed = 0;

    for (const PrivateFile &rec : all) {
        const QString sub = typeDirName(rec.type);
        if (sub.isEmpty()) {
            ++failed;
            continue;
        }

        const QString targetDir =
            QDir::cleanPath(QDir(rootPath).filePath(QStringLiteral("导入/") + sub));
        QDir().mkpath(targetDir);
        const QString currentDir = QDir::cleanPath(rec.dir);
        if (currentDir == targetDir) {
            ++already;
            continue;
        }

        const QString sourcePath = currentDir + QLatin1Char('/') + rec.blobName;
        const QString targetPath = targetDir + QLatin1Char('/') + rec.blobName;
        const bool sourceExists = QFileInfo::exists(sourcePath);
        const bool targetExists = QFileInfo::exists(targetPath);

        if (!sourceExists) {
            if (targetExists) {
                if (m_dao->updateDir(rec.id, targetDir))
                    ++already;
                else
                    ++failed;
            } else {
                ++missing;
            }
            continue;
        }

        // 源和目标同时存在时不覆盖，避免误删用户文件
        if (targetExists) {
            ++failed;
            continue;
        }

        if (!movePrivatePath(sourcePath, targetPath)) {
            ++failed;
            continue;
        }
        if (!m_dao->updateDir(rec.id, targetDir)) {
            // 回滚文件位置，保持数据库与磁盘一致
            movePrivatePath(targetPath, sourcePath);
            ++failed;
            continue;
        }
        ++moved;
    }

    if (summary) {
        *summary = QStringLiteral(
                       "私有根目录已配置：迁移 %1 个，已就位 %2 个，缺失 %3 个，失败 %4 个")
                       .arg(moved)
                       .arg(already)
                       .arg(missing)
                       .arg(failed);
    }
    return true;
}

bool Vault::backupIndex(const QUrl &targetDir)
{
    const QString dir = targetDir.isLocalFile() ? targetDir.toLocalFile() : targetDir.toString();
    if (!QDir().mkpath(dir))
        return false;

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString dbCopy = dir + QStringLiteral("/album-%1.db").arg(stamp);
    const QString jsonCopy = dir + QStringLiteral("/vault-%1.json").arg(stamp);

    // 用 VACUUM INTO 拿到一致性快照，避免直接拷 WAL 状态下的文件
    QSqlDatabase handle = m_db->handle();
    QSqlQuery q(handle);
    const bool dbOk = q.exec(QStringLiteral("VACUUM INTO '%1'").arg(dbCopy));
    if (!dbOk) {
        // 兜底：直接复制（WAL 下可能包含未合并数据，但比失败强）
        QFile::copy(m_manager->dbPath(), dbCopy);
    }

    QFile::copy(m_manager->vaultDir() + QStringLiteral("/vault.json"), jsonCopy);

    setNotice(QStringLiteral("索引已备份到 %1").arg(dir));
    return true;
}

void Vault::clearThumbnailCache()
{
    m_thumbs->clearCache();
    {
        QMutexLocker locker(&m_cacheMutex);
        m_thumbCache.clear();
    }
    refresh();
    setNotice(QStringLiteral("缩略图缓存已清理，重新打开列表会按需重建"));
}

void Vault::setLockMinutes(int minutes)
{
    if (!m_manager)
        return;
    m_manager->setLockMinutes(minutes);
    emit lockMinutesChanged();
    resetIdleTimer();
}

// ---------------------------------------------------------------- 辅助

void Vault::setBusy(bool busy)
{
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}

void Vault::setProgress(int value, const QString &text)
{
    m_progress = value;
    m_progressText = text;
    emit progressChanged();
}

void Vault::setNotice(const QString &text)
{
    if (m_notice == text)
        return;
    m_notice = text;
    emit noticeChanged();
}

void Vault::clearNotice()
{
    setNotice(QString());
}

void Vault::setNoticeExternally(const QString &text)
{
    setNotice(text);
}

void Vault::resetIdleTimer()
{
    if (!m_unlocked)
        return;
    const int minutes = m_manager ? m_manager->lockMinutes() : 5;
    if (minutes <= 0) {
        m_idleTimer->stop();
        return;
    }
    m_idleTimer->start(minutes * 60 * 1000);
}

void Vault::restartSelectionTimer()
{
    if (!m_lockTickTimer->isActive())
        m_lockTickTimer->start();
}

bool Vault::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched)
    if (!m_unlocked)
        return false;

    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseMove:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
        resetIdleTimer();
        break;
    default:
        break;
    }
    return false;
}

} // namespace album
