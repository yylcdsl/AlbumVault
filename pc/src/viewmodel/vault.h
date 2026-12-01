#pragma once

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QVector>

#include "core/namingrule.h"
#include "core/thumbnailservice.h"
#include "data/privatefile.h"
#include "viewmodel/vaultlistmodel.h"

class QEvent;

namespace album {

class Database;
class MediaProbe;
class PrivateFileDao;
class VaultManager;

// 整个应用的门面：解锁、导入、还原、回收站、重命名、缩略图、自检、重建索引。
// 对应 Android 版 MainViewModel 的职责，但不再是单例，也把“选中态”从库里挪到了内存。
class Vault : public QObject {
    Q_OBJECT
    // 状态
    Q_PROPERTY(bool initialized READ initialized NOTIFY initializedChanged)
    Q_PROPERTY(bool unlocked READ unlocked NOTIFY unlockedChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString progressText READ progressText NOTIFY progressChanged)
    Q_PROPERTY(int lockSecondsLeft READ lockSecondsLeft NOTIFY lockTick)
    // 口令位数：只用来实现“输满自动验证”，不解密任何东西
    Q_PROPERTY(int passwordLength READ passwordLength NOTIFY initializedChanged)

    // 数据与视图
    Q_PROPERTY(VaultListModel *files READ files CONSTANT)
    Q_PROPERTY(int currentType READ currentType NOTIFY currentTypeChanged)
    Q_PROPERTY(bool trashMode READ trashMode NOTIFY trashModeChanged)
    Q_PROPERTY(int displayMode READ displayMode NOTIFY displayModeChanged)
    Q_PROPERTY(bool editMode READ editMode NOTIFY editModeChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY countsChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)
    Q_PROPERTY(QVariantMap lastImportResult READ lastImportResult NOTIFY lastImportResultChanged)
    Q_PROPERTY(QString libraryPath READ libraryPath CONSTANT)
    Q_PROPERTY(QString privateRoot READ privateRoot NOTIFY privateRootChanged)
    Q_PROPERTY(QString importRoot READ importRoot NOTIFY privateRootChanged)
    Q_PROPERTY(QString exportRoot READ exportRoot NOTIFY privateRootChanged)
    Q_PROPERTY(int lockMinutes READ lockMinutes WRITE setLockMinutes NOTIFY lockMinutesChanged)

    // 类型常量：QML 里可以直接用 vault.TypeImage
    Q_PROPERTY(int TypeImage READ typeImage CONSTANT)
    Q_PROPERTY(int TypeVideo READ typeVideo CONSTANT)
    Q_PROPERTY(int TypeDoc READ typeDoc CONSTANT)

    // 编译期是否带 Qt PDF（缺模块时 PDF 预览降级为文字提示）
    Q_PROPERTY(bool pdfAvailable READ pdfAvailable CONSTANT)

public:
    explicit Vault(const QString &vaultDir, QObject *parent = nullptr);
    ~Vault() override;

    bool initialize(QString *error);

    bool initialized() const;
    bool unlocked() const { return m_unlocked; }
    bool busy() const { return m_busy; }
    int progress() const { return m_progress; }
    QString progressText() const { return m_progressText; }
    int lockSecondsLeft() const;
    int passwordLength() const;

    VaultListModel *files() const { return m_model; }
    int currentType() const { return m_currentType; }
    bool trashMode() const { return m_trashMode; }
    int displayMode() const { return m_displayMode; }
    bool editMode() const { return m_editMode; }
    int selectedCount() const { return m_selected.size(); }
    QVariantMap counts() const { return m_counts; }
    QString statusText() const { return m_statusText; }
    QString notice() const { return m_notice; }
    QVariantMap lastImportResult() const { return m_lastImportResult; }
    QString libraryPath() const;
    QString privateRoot() const;
    // 私密内容目录：<私有根目录>/导入
    QString importRoot() const;
    // 固定导出目录：<私有根目录>/导出；未配置私有根目录时退回库目录下的 导出
    QString exportRoot() const;
    // 按模块返回导出目录：导出/图片、导出/视频、导出/文档、导出/其他
    QString exportDirForType(int type) const;
    int lockMinutes() const;

    int typeImage() const { return NamingRule::TypeImage; }
    int typeVideo() const { return NamingRule::TypeVideo; }
    int typeDoc() const { return NamingRule::TypeDoc; }

#ifdef ALBUM_HAVE_QTPDF
    bool pdfAvailable() const { return true; }
#else
    bool pdfAvailable() const { return false; }
#endif

    // 供 QML 的 ImageProvider 调用
    QImage thumbnailFor(int recordId);

    // 手动顺序排序（纯函数，自检也直接调）：order 是按用户拖拽/移到最前排好的原始文件名，
    // 命中 order 的按 order 排前面，新导入的（不在 order 里）保持默认顺序排在后面
    static QVector<PrivateFile> orderByPins(const QStringList &pins,
                                            const QVector<PrivateFile> &rows);

public slots:
    // --- 口令 ---
    bool setupPassword(const QString &password);
    bool unlock(const QString &password);
    void lock();
    bool changePassword(const QString &oldPassword, const QString &newPassword);

    // --- 视图 ---
    void switchType(int type);
    void openTrash();
    void closeTrash();
    void toggleDisplayMode();
    void enterEditMode();
    void exitEditMode();
    void toggleSelect(int recordId);
    void selectAll();
    void clearSelection();
    void refresh();

    // --- 排序 ---
    // 把选中的条目移到第一位（按列表顺序），不再记录“置顶”状态
    Q_INVOKABLE void moveSelectedToFront();
    // 拖拽排序：把当前列表第 from 行插到第 to 行（下标都是列表里的可见行）
    Q_INVOKABLE void reorderRow(int from, int to);

    // 当前恰好选中 1 条时返回其 id，否则 -1（重命名入口用）
    Q_INVOKABLE int singleSelectedId() const;

    // --- 导入 / 导出 / 回收站 ---
    bool importPaths(const QStringList &paths);
    // 视频截图直接写成图片私密文件，返回新记录 id；失败返回 -1 并设置 notice
    Q_INVOKABLE int importVideoFrame(const QImage &image, int videoRecordId, int positionMs);
    // 跨端同步接收：tempPath 是已写完并校验过的临时文件（inbox/.incoming），
    // 改名进 inbox/ 后入库；失败时不留下脏记录
    bool importIncoming(const QString &tempPath, const QString &originName, int type,
                        int *recordId, QString *error);
    QStringList syncedDirsIn(const QStringList &paths) const;
    bool restoreSelected();
    bool trashSelected();
    bool restoreFromTrashSelected();
    bool purgeSelected();
    bool purgeAllTrash();
    bool renameRecord(int recordId, const QString &newName);

    // --- 查看 ---
    QUrl fileUrl(int recordId);
    // 记录对应的私密文件绝对路径（跨端同步发送用），不存在返回空
    Q_INVOKABLE QString recordPath(int recordId) const;
    QVariantMap recordInfo(int recordId);
    // 批量“发送到手机”：把当前选中的记录整理成 path/name/type 列表，一个接一个发
    Q_INVOKABLE QVariantList selectedSendItems();
    QString docHtml(int recordId);
    Q_INVOKABLE QString docText(int recordId);
    Q_INVOKABLE bool saveDocText(int recordId, const QString &text);
    int neighborId(int recordId, int delta);

    // 复制一份到库目录 temp/ 用系统默认程序打开（.private 后缀没有文件关联）
    Q_INVOKABLE bool openExternally(int recordId);

    // --- 维护 ---
    void startIntegrityCheck();
    int reindexDirectory(const QString &dir);
    // 设置私有根目录，创建 导入/图片/视频/文档/漫画 与 导出/...，并迁移旧根目录内容
    Q_INVOKABLE bool configurePrivateRoot(const QUrl &dir);
    bool backupIndex(const QUrl &targetDir);
    void clearThumbnailCache();
    void setLockMinutes(int minutes);

    void clearNotice();
    void setNoticeExternally(const QString &text);

    // 口令尝试被锁定时的剩余秒数（0 = 未锁定）
    Q_INVOKABLE int lockoutSecondsLeft() const;

signals:
    void initializedChanged();
    void unlockedChanged();
    void busyChanged();
    void progressChanged();
    void currentTypeChanged();
    void trashModeChanged();
    void displayModeChanged();
    void editModeChanged();
    void selectionChanged();
    void countsChanged();
    void statusChanged();
    void noticeChanged();
    void lastImportResultChanged();
    void lockMinutesChanged();
    void privateRootChanged();
    void lockTick();
    void importFinished(int okCount, int failedCount);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // 导入单个文件：校验 -> 改名 -> 入库（失败则改名回滚）
    bool importOne(const QString &sourcePath, PrivateFile *out, QString *error);
    void queueThumbnailJobs(const QVector<PrivateFile> &files);
    void generateImageThumbAsync(const PrivateFile &file);
    void onMediaProbed(int recordId, int durationMs, int width, int height, bool thumbSaved);
    void completeThumb(int recordId, bool hasThumb, int durationMs, int width, int height);

    QVector<PrivateFile> selectedRecords() const;
    // 手动顺序：每个类型一份“原始文件名”列表，存在 QSettings（order/image、order/video、order/doc）
    static QString orderKeyForType(int type);
    static QStringList manualOrder(int type);
    static void setManualOrder(int type, const QStringList &list);
    void setBusy(bool busy);
    void setProgress(int value, const QString &text);
    void setNotice(const QString &text);
    QString storageDirForType(int type, const QString &fallback) const;
    bool migrateLayoutToImport(const QString &rootPath, QString *summary);
    bool migratePrivateFiles(const QString &rootPath, QString *summary);
    void refreshCounts();
    void updateStatusText();
    void resetIdleTimer();
    void restartSelectionTimer();
    // 缩略图内存表维护（受 m_cacheMutex 保护）
    void rememberThumbs(const QVector<PrivateFile> &rows);
    void forgetThumb(int recordId);

    VaultManager *m_manager = nullptr;
    Database *m_db = nullptr;
    PrivateFileDao *m_dao = nullptr;
    ThumbnailService *m_thumbs = nullptr;
    MediaProbe *m_probe = nullptr;
    VaultListModel *m_model = nullptr;
    QTimer *m_idleTimer = nullptr;
    QTimer *m_lockTickTimer = nullptr;

    bool m_unlocked = false;
    bool m_busy = false;
    bool m_trashMode = false;
    bool m_editMode = false;
    int m_currentType = NamingRule::TypeImage;
    int m_displayMode = 0;    // 0=网格 1=列表
    int m_progress = 0;
    QString m_progressText;
    QString m_notice;
    QString m_statusText;
    QVariantMap m_counts;
    QVariantMap m_lastImportResult;

    QSet<int> m_selected;
    QHash<int, QImage> m_thumbCache;     // 简单 LRU：超过上限就整体清空重建
    // 缩略图名映射：ImageProvider 可能在 QML 的异步加载线程里调用，
    // 那里绝对不能碰 QSqlDatabase（连接只能在其创建线程使用），所以只查这张内存表
    QHash<int, QString> m_thumbNames;
    mutable QMutex m_cacheMutex;          // 保护 m_thumbCache / m_thumbNames

    // 自检分片游标
    int m_integrityIndex = 0;
    QVector<PrivateFile> m_integrityQueue;
};

} // namespace album
