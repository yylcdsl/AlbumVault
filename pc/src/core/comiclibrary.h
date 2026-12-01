#pragma once

#include <QObject>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace album {

// 漫画库：只读解析漫画根目录下的 UUID/JSON 结构，隐藏状态与显示开关存 QSettings。
// 与 Android 端共用同一套目录契约：
//   comic/
//     <uuid>.comicindex.private
//     <comic-uuid>/
//       <uuid>.chapterindex.private
//       <uuid>.image.private
//       <chapter-uuid>/<uuid>.image.private
class ComicLibrary : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootPathChanged)
    Q_PROPERTY(QVariantList comics READ comics NOTIFY comicsChanged)
    Q_PROPERTY(QVariantList chapters READ chapters NOTIFY chaptersChanged)
    Q_PROPERTY(QVariantList pages READ pages NOTIFY pagesChanged)
    Q_PROPERTY(int currentComic READ currentComic NOTIFY currentComicChanged)
    Q_PROPERTY(int currentChapter READ currentChapter NOTIFY currentChapterChanged)
    Q_PROPERTY(QString currentComicTitle READ currentComicTitle NOTIFY currentComicChanged)
    Q_PROPERTY(QString currentComicSubtitle READ currentComicSubtitle NOTIFY currentComicChanged)
    Q_PROPERTY(QString currentChapterTitle READ currentChapterTitle NOTIFY currentChapterChanged)
    Q_PROPERTY(bool showHiddenComics READ showHiddenComics WRITE setShowHiddenComics
               NOTIFY showHiddenComicsChanged)
    Q_PROPERTY(bool showHiddenChapters READ showHiddenChapters WRITE setShowHiddenChapters
               NOTIFY showHiddenChaptersChanged)
    Q_PROPERTY(bool showHiddenPages READ showHiddenPages WRITE setShowHiddenPages
               NOTIFY showHiddenPagesChanged)
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
    Q_PROPERTY(QString syncStatus READ syncStatus NOTIFY syncStatusChanged)
    Q_PROPERTY(bool packaging READ packaging NOTIFY packagingChanged)
    Q_PROPERTY(int packageProgress READ packageProgress NOTIFY packageProgressChanged)
    Q_PROPERTY(bool importing READ importing NOTIFY importingChanged)
    Q_PROPERTY(QString importStatus READ importStatus NOTIFY importStatusChanged)
    Q_PROPERTY(QString importSourcePath READ importSourcePath WRITE setImportSourcePath
               NOTIFY importSourcePathChanged)
    Q_PROPERTY(QVariantList importCandidates READ importCandidates
               NOTIFY importCandidatesChanged)
    Q_PROPERTY(QString importSummary READ importSummary NOTIFY importSummaryChanged)
    Q_PROPERTY(QString comicWebStatus READ comicWebStatus NOTIFY comicWebStatusChanged)
    Q_PROPERTY(bool restoring READ restoring NOTIFY restoringChanged)
    Q_PROPERTY(QString restoreStatus READ restoreStatus NOTIFY restoreStatusChanged)
    Q_PROPERTY(bool deleting READ deleting NOTIFY deletingChanged)
    Q_PROPERTY(int deleteProgress READ deleteProgress NOTIFY deleteProgressChanged)
    Q_PROPERTY(QString deleteStatus READ deleteStatus NOTIFY deleteStatusChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)

public:
    explicit ComicLibrary(const QString &appDataRoot, QObject *parent = nullptr);

    QString rootPath() const { return m_rootPath; }
    QVariantList comics() const { return m_comics; }
    QVariantList chapters() const { return m_chapters; }
    QVariantList pages() const { return m_pages; }
    int currentComic() const { return m_currentComic; }
    int currentChapter() const { return m_currentChapter; }
    QString currentComicTitle() const;
    QString currentComicSubtitle() const;
    QString currentChapterTitle() const;
    bool showHiddenComics() const { return m_showHiddenComics; }
    bool showHiddenChapters() const { return m_showHiddenChapters; }
    bool showHiddenPages() const { return m_showHiddenPages; }
    bool syncing() const { return m_syncing; }
    QString syncStatus() const { return m_syncStatus; }
    bool packaging() const { return m_packaging; }
    int packageProgress() const { return m_packageProgress; }
    bool importing() const { return m_importing; }
    QString importStatus() const { return m_importStatus; }
    QString importSourcePath() const { return m_importSourcePath; }
    QVariantList importCandidates() const { return m_importCandidates; }
    QString importSummary() const { return m_importSummary; }
    QString comicWebStatus() const { return m_comicWebStatus; }
    bool restoring() const { return m_restoring; }
    QString restoreStatus() const { return m_restoreStatus; }
    bool deleting() const { return m_deleting; }
    int deleteProgress() const { return m_deleteProgress; }
    QString deleteStatus() const { return m_deleteStatus; }
    QString notice() const { return m_notice; }

    bool isUnderRoot(const QString &path) const;

public slots:
    void setRootPath(const QString &path);
    // 固定导出目录：恢复（解密导出）时不再弹目录选择
    void setExportPath(const QString &path);
    // 导入外部单部漫画：复制并加密到 <私有根目录>/漫画
    void importComic(const QUrl &dir);
    // 从 comic-library/comic 直接导入或更新，不弹系统文件夹选择框
    void setImportSourcePath(const QString &path);
    Q_INVOKABLE void refreshImportCandidates();
    Q_INVOKABLE void importLibraryComic(int index);
    // 启动 comic-tools 里的本地下载服务，并打开下载页面
    Q_INVOKABLE void startComicDownloadService();
    // 恢复：把库里 .image.private 的页面还原成普通图片，导出到指定目录
    // index < 0 时使用当前打开的漫画
    void restoreComic(int index, const QUrl &destDir);
    // 恢复并直接导出到固定的 <私有根目录>/导出
    void restoreComicToExport(int index);
    void refresh();
    void openComic(int index);
    void openChapter(int rawIndex);
    void nextChapter();
    void prevChapter();
    void hideChapter(int rawIndex, bool hidden);
    // 隐藏整部漫画：index 为 comics 数组里的下标（即 m_comicData 下标）
    void hideComic(int index, bool hidden);
    // 手动顺序：把某部漫画排到第一位（不再记录“置顶”状态），顺序存本机 QSettings
    Q_INVOKABLE void moveComicToFront(int index);
    // 拖拽排序：把网格里第 from 部（m_comicData 下标）插到第 to 部之前
    Q_INVOKABLE void reorderComic(int from, int to);
    void hidePage(int rawIndex, bool hidden);
    // 批量隐藏/取消隐藏：rawIndexes 为页在章节 pages 数组中的下标
    void hidePages(const QVariantList &rawIndexes, bool hidden);
    // 删除整部漫画：递归删除漫画目录，并从所有总索引中移除对应条目
    void deleteComic(int index);
    void setShowHiddenComics(bool value);
    void setShowHiddenChapters(bool value);
    void setShowHiddenPages(bool value);
    void syncToAndroid();
    // 批量发送选中的漫画（indexes 为 comics 数组下标）；手机只需确认一次
    Q_INVOKABLE void syncComics(const QVariantList &indexes);
    // 单部漫画同步：index < 0 时用当前打开的漫画；整部覆盖手机上同名漫画
    void syncComic(int index);
    // P0-10：只同步选中的章节（rawIndexes 为空则等同于同步当前这部漫画）
    void syncChapters(const QVariantList &rawIndexes);
    void finishSync(bool ok, const QString &message);
    // 数据已全部送达手机，剩下是手机端解压/写盘：状态行切成"正在导入"，
    // 但 syncing 仍为 true，等 RESULT 后由 finishSync 收尾并推进整库队列
    void onTransferDone();
    void clearNotice();

signals:
    void rootPathChanged();
    void comicsChanged();
    void chaptersChanged();
    void pagesChanged();
    void currentComicChanged();
    void currentChapterChanged();
    void showHiddenComicsChanged();
    void showHiddenChaptersChanged();
    void showHiddenPagesChanged();
    void syncingChanged();
    void syncStatusChanged();
    void packagingChanged();
    void packageProgressChanged();
    void importingChanged();
    void importStatusChanged();
    void importSourcePathChanged();
    void importCandidatesChanged();
    void importSummaryChanged();
    void comicWebStatusChanged();
    void restoringChanged();
    void restoreStatusChanged();
    void deletingChanged();
    void deleteProgressChanged();
    void deleteStatusChanged();
    void restoreFinished(bool ok, const QString &message);
    void noticeChanged();
    // 打包完成，交给 main.cpp 里的 DeviceSyncServer 发送（type=4）
    // mode："merge"=手机端按章节合并；"replace"=整部覆盖同名漫画；空=整体替换漫画目录
    // remaining：这次批量里本包之后还剩几部，手机据此只确认一次并连续接收
    void packageReady(const QString &zipPath, const QString &originName, const QString &mode,
                      int remaining);

private:
    struct ChapterData {
        int number = 0;
        QString name;
        QString label;
        QString dir;
        QStringList pages;
    };
    struct ComicData {
        QString title;
        QString subtitle;
        QString dir;
        QString cover;
        QString chaptersFile;
        QString sourceDir;
        QString sourceVersion;
        QVector<ChapterData> chapters;
    };
    struct ImportCandidateData {
        QString title;
        QString subtitle;
        QString sourceDir;
        QString chapterIndex;
        QString cover;
        QString sourceVersion;
        QString targetDir;
        int chapterCount = 0;
        int pageCount = 0;
        bool imported = false;
        bool needsUpdate = false;
    };

    void loadSettings();
    void saveHidden();
    // 按 QSettings 里记的置顶顺序重排 m_comicData（置顶的按顺序在前，其余保持原顺序）
    void applyPinOrder();
    // 用 m_comicData 重建 m_comics 视图数组（index 即 m_comicData 下标）
    void rebuildComicMaps();
    void rebuildChapters();
    void rebuildPages();
    void setNotice(const QString &text);
    void setImportSummary(const QString &text);
    QString resolveImportSourcePath() const;
    QString resolveComicToolsPath() const;
    bool isComicWebPortOpen() const;
    void setComicWebStatus(const QString &text);
    // 导入/更新共用入口：replaceDir 非空时替换原来那部漫画
    void beginComicImport(const QString &sourcePath, const QString &sourceDir,
                          const QString &sourceVersion, const QString &replaceDir);
    // 删除完成后在 GUI 线程更新索引、隐藏状态和列表
    void finishDeleteComic(const QString &rootPath, const QString &comicDirName,
                           const QString &title, bool ok);
    // 打包 + 交给发送通道；extraFiles 是要额外写进 zip 的索引 JSON（键=包内相对路径）
    void packageAndSync(const QString &comicRoot, const QStringList &files,
                        const QHash<QString, QByteArray> &extraFiles, const QString &mode,
                        const QString &statusText, bool prepareOnly = false,
                        const QString &title = QString());
    // 把某部漫画的指定章节（picked）打包发送，mode 决定手机端导入方式
    bool packageComicChapters(int comicIndex, const QVector<ChapterData> &picked,
                              const QString &mode, const QString &statusText,
                              bool prepareOnly = false, const QString &title = QString());
    // 当前一部正在发送时，提前把队列里的下一部打好包
    void prepareNextComicInBatch();
    // 整库同步：发送当前一部时，后台打包下一部
    void sendNextComicInBatch();
    // 批量发送公共入口：queue 为选中的 m_comicData 下标
    void startBatchSync(const QVector<int> &queue, bool wholeLibrary);
    QString imageUrl(const QString &path) const;
    // 整部漫画的隐藏键：dir + "|"，与 chapterKey/pageKey 共用同一个集合
    QString comicKey(const ComicData &comic) const;
    QString chapterKey(const ComicData &comic, const ChapterData &chapter) const;
    QString pageKey(const ComicData &comic, const ChapterData &chapter, const QString &page) const;
    bool isSafeSegment(const QString &name) const;
    const ComicData *currentComicData() const;
    const ChapterData *chapterByRawIndex(int rawIndex) const;

    QString m_appDataRoot;
    QString m_rootPath;
    QString m_exportPath;
    QVariantList m_comics;
    QVariantList m_chapters;
    QVariantList m_pages;
    QVector<ComicData> m_comicData;
    int m_currentComic = -1;
    int m_currentChapter = -1;
    QSet<QString> m_hidden;
    QStringList m_pinOrder;   // 置顶漫画目录（UUID）顺序
    bool m_showHiddenComics = false;
    bool m_showHiddenChapters = false;
    bool m_showHiddenPages = false;
    bool m_syncing = false;
    bool m_packageSent = false;
    bool m_packaging = false;
    int m_packageProgress = 0;   // 打包 zip 的 0-100 进度
    // 流水线：当前一部在发送时，提前打包下一部
    bool m_preparing = false;
    bool m_preparedReady = false;
    bool m_sendNextWhenPrepared = false;
    QString m_preparedZip;
    QString m_preparedMode;
    QString m_preparedTitle;
    int m_preparedIndex = -1;
    QString m_sendComicTitle;
    bool m_importing = false;
    bool m_restoring = false;
    bool m_deleting = false;
    int m_deleteProgress = 0;   // 0-100；< 0 表示仍在统计文件
    QString m_deleteStatus;
    // 整库同步队列（存 m_comicData 下标），逐部串行发送
    QVector<int> m_syncQueue;
    int m_syncQueueTotal = 0;
    int m_syncQueueDone = 0;
    bool m_batchSync = false;
    bool m_batchWholeLibrary = true;
    QString m_syncStatus;
    QString m_importStatus;
    QString m_importSourcePath;
    bool m_importSourceManual = false;
    QVariantList m_importCandidates;
    QVector<ImportCandidateData> m_importCandidateData;
    QString m_importSummary;
    QString m_comicWebStatus;
    QString m_restoreStatus;
    QString m_pendingZip;
    QString m_notice;
};

} // namespace album
