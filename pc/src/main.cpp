#include <QDir>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QDateTime>
#include <QImage>
#include <QIcon>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include "app/selftest.h"
#include "core/devicesync/devicesyncserver.h"
#include "core/devicesync/discovery.h"
#include "core/comicimageprovider.h"
#include "core/comiclibrary.h"
#include "core/namingrule.h"
#include "core/thumbprovider.h"
#include "viewmodel/vault.h"
#include "video/albumvideoitem.h"
#include "video/audiothread.h"
#include "video/sharedclock.h"
#include "video/videothread.h"
#include "video/yuvframe.h"

#include <QtQml/qqml.h>

namespace {

// GUI 子系统看不到 stdout/stderr，把所有 Qt 消息（含 QML 报错）落到文件
void installMessageHandler(const QString &root)
{
    static bool installed = false;
    if (installed)
        return;
    installed = true;
    const QString path = root + QStringLiteral("/logs/qt-msg.txt");
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
        const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
        const QString path = localAppData + QStringLiteral("/AlbumVault/logs/qt-msg.txt");
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
            return;
        QTextStream(&f) << QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.fff"))
                        << QStringLiteral(" [") << int(type) << QStringLiteral("] ") << msg
                        << QStringLiteral("  (") << ctx.file << QStringLiteral(":")
                        << ctx.line << QStringLiteral(")\n");
        f.close();
    });
}

// 库根：%LOCALAPPDATA%\AlbumVault（刻意不放同步盘，避免 .private 文件被整体上传）
QString vaultRootDir()
{
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty())
        return localAppData + QStringLiteral("/AlbumVault");
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

// 开发用：--ui-smoke <video> 真加载 Main.qml 并打开视频播放器，
// 用 100ms 心跳测主线程有没有被堵住（最大间隔写进日志）。
int runUiSmoke(QGuiApplication &app, const QString &root, const QString &videoPath)
{
    const QString work = root + QStringLiteral("/ui-smoke");
    QDir(work).removeRecursively();
    QDir().mkpath(work);

    QFile logFile(work + QStringLiteral("/ui-smoke.txt"));
    if (!logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return 1;
    QTextStream log(&logFile);

    album::Vault vault(work + QStringLiteral("/vault"));
    QString err;
    if (!vault.initialize(&err)) {
        log << "init failed: " << err << "\n";
        return 3;
    }
    if (!vault.setupPassword(QStringLiteral("smoke-pwd"))) {
        log << "setPassword failed\n";
        return 3;
    }

    // 保留源扩展名：音频冒烟要按 .mp3/.m4a 判定音频分支，不能一律改成 mp4
    const QString ext = QFileInfo(videoPath).suffix().toLower();
    const QString copy = work + QStringLiteral("/clip.")
                         + (ext.isEmpty() ? QStringLiteral("mp4") : ext);
    QFile::remove(copy);
    if (!QFile::copy(videoPath, copy)) {
        log << "copy failed: " << videoPath << "\n";
        return 3;
    }
    if (!vault.importPaths({ copy })) {
        log << "import failed\n";
        return 4;
    }
    vault.switchType(vault.typeVideo());
    const album::PrivateFile *row = vault.files()->recordAt(0);
    if (!row) {
        log << "no record after import\n";
        return 4;
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    // 冒烟测试里也注册 deviceSync（不监听端口），保证 QML 绑定路径与正式进程一致
    album::sync::DeviceSyncServer syncServer(work);
    album::ComicLibrary comic(work + QStringLiteral("/vault"));
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("thumb"), new album::ThumbProvider(&vault));
    engine.addImageProvider(QStringLiteral("comic"), new album::ComicImageProvider(&comic));
    engine.rootContext()->setContextProperty(QStringLiteral("vault"), &vault);
    engine.rootContext()->setContextProperty(QStringLiteral("deviceSync"), &syncServer);
    engine.rootContext()->setContextProperty(QStringLiteral("comic"), &comic);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        log << "Main.qml load failed\n";
        return 5;
    }

    QObject *rootObj = engine.rootObjects().first();
    // 冒烟时顺便把漫画页切出来，确保 ComicPage 的委托和数据绑定也被实例化
    if (QObject *libraryPage = rootObj->findChild<QObject *>(QStringLiteral("libraryPage")))
        libraryPage->setProperty("comicMode", true);
    log << "record id=" << row->id << " path=" << row->filePath() << "\n";
    log.flush();

    // 等价于在视频页点一下卡片
    rootObj->setProperty("viewerRecordId", row->id);
    rootObj->setProperty("viewerKind", QStringLiteral("video"));
    log << "viewer opened\n";
    log.flush();

    qint64 last = QDateTime::currentMSecsSinceEpoch();
    const qint64 startMs = last;
    qint64 maxGap = 0;
    int ticks = 0;
    int captureBaseMs = -1;
    int captureNextMs = -1;
    int capturePreviousMs = -1;
    bool captureSaved = false;
    QString pausedFrameBefore;
    QString pausedFrameAfter;
    bool pausedPreviewOk = false;
    auto frameHash = [](album::AlbumVideoItem *viewer) -> QString {
        const QImage image = viewer->captureImage();
        if (image.isNull())
            return QString();
        return QString::fromLatin1(QCryptographicHash::hash(
            QByteArray(reinterpret_cast<const char *>(image.constBits()), int(image.sizeInBytes())),
            QCryptographicHash::Md5).toHex());
    };
    QTimer tick;
    tick.setInterval(100);
    QObject::connect(&tick, &QTimer::timeout, [&]() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        maxGap = qMax(maxGap, now - last);
        last = now;
        ++ticks;
        log << "tick " << ticks << " t=" << (now - startMs) << "\n";
        log.flush();
    });
    tick.start();

    // 场景一：连续拖拽（第 3 秒起每 400ms 跳一次）
    const int seekTargets[3] = { 30000, 90000, 150000 };
    for (int i = 0; i < 3; ++i) {
        const int target = seekTargets[i];
        QTimer::singleShot(3000 + i * 400, [&, target]() {
            album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
            if (viewer) {
                viewer->seekTo(target);
                log << "seek -> " << target << "\n";
                log.flush();
            }
        });
    }

    // 场景二：拖到末尾（播完应触发 playbackEnded），再拖回 30 秒
    // 线程如果播完就退出，这一拖会完全没反应，就是"到末尾后再拖不播"那个 bug
    QTimer::singleShot(5000, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer && viewer->durationMs() > 0) {
            const int nearEnd = qMax(0, viewer->durationMs() - 800);
            viewer->seekTo(nearEnd);
            log << "seek near end " << nearEnd << "\n";
            log.flush();
        }
    });
    QTimer::singleShot(7000, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            log << "at eof pos=" << viewer->positionMs()
                << " playing=" << viewer->playing() << "\n";
            viewer->seekTo(30000);
            log << "seek back to 30000\n";
            log.flush();
        }
    });

    // 场景三：真实走 QML 截图入口，验证暂停、前后逐帧和 QImage 跨 QML 入库。
    QTimer::singleShot(7500, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        QObject *playerPage = rootObj->findChild<QObject *>(QStringLiteral("videoPlayerPage"));
        if (viewer && playerPage) {
            captureBaseMs = viewer->positionMs();
            QMetaObject::invokeMethod(playerPage, "beginCapture");
            log << "capture begin pos=" << captureBaseMs << "\n";
        } else {
            log << "capture page or viewer not found\n";
        }
        log.flush();
    });
    QTimer::singleShot(7900, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer)
            viewer->stepFrame(1);
    });
    QTimer::singleShot(8300, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            captureNextMs = viewer->positionMs();
            log << "capture next pos=" << captureNextMs << "\n";
            viewer->stepFrame(-1);
            log.flush();
        }
    });
    QTimer::singleShot(8700, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        QObject *playerPage = rootObj->findChild<QObject *>(QStringLiteral("videoPlayerPage"));
        if (viewer && playerPage) {
            capturePreviousMs = viewer->positionMs();
            QMetaObject::invokeMethod(playerPage, "saveCapture");
            captureSaved = vault.counts().value(QStringLiteral("image")).toInt() == 1
                           && !playerPage->property("captureMode").toBool();
            log << "capture previous pos=" << capturePreviousMs
                << " saved=" << captureSaved
                << " error=" << playerPage->property("captureError").toString() << "\n";
            log.flush();
        }
    });

    // 场景四：暂停后跳转，画面必须同步到目标时间点（而不是停在旧帧）。
    QTimer::singleShot(9000, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            pausedFrameBefore = frameHash(viewer);
            viewer->previewSeek(90000);
            log << "paused preview -> 90000 from pos=" << viewer->positionMs() << "\n";
            log.flush();
        }
    });
    QTimer::singleShot(9600, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            pausedFrameAfter = frameHash(viewer);
            pausedPreviewOk = !pausedFrameBefore.isEmpty()
                              && !pausedFrameAfter.isEmpty()
                              && pausedFrameBefore != pausedFrameAfter
                              && !viewer->playing();
            log << "paused preview pos=" << viewer->positionMs()
                << " changed=" << (pausedFrameBefore != pausedFrameAfter)
                << " playing=" << viewer->playing()
                << " ok=" << pausedPreviewOk << "\n";
            log.flush();
        }
    });

    // 采样音画偏差：positionMs 是最后一个送达帧的 pts，clockMs 是音频时钟
    QTimer probe;
    probe.setInterval(200);
    QObject::connect(&probe, &QTimer::timeout, [&]() {
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            log << "probe pos=" << viewer->positionMs()
                << " clock=" << viewer->clockMs()
                << " seekLat=" << viewer->seekLatencyMs()
                << " diffMs=" << (viewer->positionMs() - viewer->clockMs()) << "\n";
            log.flush();
        }
    });
    probe.start();

    QTimer::singleShot(11000, [&]() {
        // 回归判定：播放器确实在推进（位置 > 0、有总时长、没有错误）
        album::AlbumVideoItem *viewer = rootObj->findChild<album::AlbumVideoItem *>();
        if (viewer) {
            log << "player positionMs=" << viewer->positionMs()
                << " durationMs=" << viewer->durationMs()
                << " res=" << viewer->videoWidth() << "x" << viewer->videoHeight()
                << " playing=" << viewer->playing()
                << " error=" << viewer->errorText() << "\n";
        } else {
            log << "player item not found\n";
        }
        const bool captureStepOk = captureNextMs > captureBaseMs
                                   && capturePreviousMs < captureNextMs;
        log << "ticks=" << ticks << " maxGapMs=" << maxGap
            << " captureStepOk=" << captureStepOk << " captureSaved=" << captureSaved
            << " pausedPreviewOk=" << pausedPreviewOk << "\n";
        log.flush();
        logFile.close();
        app.exit(captureStepOk && captureSaved && pausedPreviewOk ? 0 : 6);
    });

    return app.exec();
}

// 开发用：--audio-smoke <音频> 真加载 Main.qml 并打开音频页，
// 4 秒后检查 MediaPlayer 是否拿到时长并开始推进，专门验证音频分支。
int runAudioSmoke(QGuiApplication &app, const QString &root, const QString &audioPath)
{
    const QString work = root + QStringLiteral("/audio-smoke");
    QDir(work).removeRecursively();
    QDir().mkpath(work);

    QFile logFile(work + QStringLiteral("/audio-smoke.txt"));
    if (!logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return 1;
    QTextStream log(&logFile);

    album::Vault vault(work + QStringLiteral("/vault"));
    QString err;
    if (!vault.initialize(&err)) {
        log << "init failed: " << err << "\n";
        return 3;
    }
    if (!vault.setupPassword(QStringLiteral("smoke-pwd"))) {
        log << "setPassword failed\n";
        return 3;
    }

    const QString ext = QFileInfo(audioPath).suffix().toLower();
    const QString copy = work + QStringLiteral("/clip.")
                         + (ext.isEmpty() ? QStringLiteral("mp3") : ext);
    QFile::remove(copy);
    if (!QFile::copy(audioPath, copy)) {
        log << "copy failed: " << audioPath << "\n";
        return 3;
    }
    if (!vault.importPaths({copy})) {
        log << "import failed\n";
        return 4;
    }
    vault.switchType(vault.typeVideo());
    const album::PrivateFile *row = vault.files()->recordAt(0);
    if (!row) {
        log << "no record after import\n";
        return 4;
    }
    log << "record id=" << row->id << " name=" << row->originName
        << " isAudio=" << album::NamingRule::isAudioName(row->originName) << "\n";
    log.flush();

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    album::sync::DeviceSyncServer syncServer(work);
    album::ComicLibrary comic(work + QStringLiteral("/vault"));
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("thumb"), new album::ThumbProvider(&vault));
    engine.addImageProvider(QStringLiteral("comic"), new album::ComicImageProvider(&comic));
    engine.rootContext()->setContextProperty(QStringLiteral("vault"), &vault);
    engine.rootContext()->setContextProperty(QStringLiteral("deviceSync"), &syncServer);
    engine.rootContext()->setContextProperty(QStringLiteral("comic"), &comic);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        log << "Main.qml load failed\n";
        return 5;
    }

    QObject *rootObj = engine.rootObjects().first();
    rootObj->setProperty("viewerRecordId", row->id);
    rootObj->setProperty("viewerKind", QStringLiteral("video"));

    QTimer::singleShot(4000, [&]() {
        QObject *audioPage = rootObj->findChild<QObject *>(QStringLiteral("audioPlayerPage"));
        bool ok = false;
        if (audioPage) {
            const int position = audioPage->property("playbackPosition").toInt();
            const int duration = audioPage->property("playbackDuration").toInt();
            const bool playing = audioPage->property("isPlaying").toBool();
            const QString error = audioPage->property("errorText").toString();
            ok = duration > 0 && position > 0 && playing && error.isEmpty();
            log << "audio page pos=" << position << " duration=" << duration
                << " playing=" << playing << " error=" << error << "\n";
        } else {
            log << "audio page not found\n";
        }
        log.flush();
        logFile.close();
        app.exit(ok ? 0 : 7);
    });

    return app.exec();
}

// 开发用：--video-decode <视频> [秒数]
// 只跑解码线程：不上屏、不发声、不做色彩转换，用来判断崩溃到底在解码侧还是渲染侧。
int runVideoDecode(QGuiApplication &app, const QString &root, const QString &path, int seconds)
{
    QFile logFile(root + QStringLiteral("/logs/decode-trace.txt"));
    if (!logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return 2;
    QTextStream log(&logFile);

    album::SharedClock clock;
    album::YuvFrameBuffer buffer;
    album::VideoThread video(&clock, &buffer, nullptr);
    qint64 frames = 0;
    qint64 bytes = 0;
    QObject::connect(&video, &album::VideoThread::frameReady, [&]() {
        ++frames;
    });
    QObject::connect(&video, &album::VideoThread::videoError, [&](const QString &msg) {
        log << "error: " << msg << "\n";
        log.flush();
        app.exit(7);
    });
    QObject::connect(&video, &album::VideoThread::durationKnown, [&](qint64 ms) {
        log << "duration " << ms << "\n";
        log.flush();
    });

    video.openFile(path);
    video.start();

    QTimer probe;
    probe.setInterval(500);
    QObject::connect(&probe, &QTimer::timeout, [&]() {
        log << "frames=" << frames << "\n";
        log.flush();
    });
    probe.start();

    QTimer::singleShot(seconds * 1000, [&]() {
        video.stop();
        video.wait();
        log << "done frames=" << frames << " bytes=" << bytes << "\n";
        log.flush();
        logFile.close();
        app.exit(0);
    });

    return app.exec();
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("AlbumVault"));
    app.setOrganizationName(QStringLiteral("AlbumVault"));
    app.setApplicationDisplayName(QStringLiteral("私密相册"));
    app.setWindowIcon(QIcon(QStringLiteral(":/app_icon.png")));
    QGuiApplication::setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 10));

    // 自研播放内核（FFmpeg 解码 + 独立音频线程 + QSG 渲染）注册给 QML
    qmlRegisterType<album::AlbumVideoItem>("AlbumVideo", 1, 0, "VideoItem");

    const QString root = vaultRootDir();
    installMessageHandler(root);

    // 自检模式：跑完核心逻辑就退出，不建窗口
    if (app.arguments().contains(QStringLiteral("--selftest"))) {
        return album::runSelfTest(root, root + QStringLiteral("/logs/selftest.txt"));
    }

    // 维护命令：--set-private-root <目录>，创建私密子目录与 导出 目录并迁移现有私密文件
    const int privateRootIndex = app.arguments().indexOf(QStringLiteral("--set-private-root"));
    if (privateRootIndex > 0 && privateRootIndex + 1 < app.arguments().size()) {
        album::Vault vault(root);
        QString error;
        if (!vault.initialize(&error)) {
            qCritical() << "初始化库失败:" << error;
            return 1;
        }
        const QString path = app.arguments().at(privateRootIndex + 1);
        const bool ok = vault.configurePrivateRoot(QUrl::fromLocalFile(path));
        qInfo() << "私有根目录配置:" << path << "结果:" << ok
                << "当前:" << vault.privateRoot();
        return ok ? 0 : 1;
    }

    // 开发用漫画解析自检：--comic-selftest <漫画根目录>
    const int comicSmokeIndex = app.arguments().indexOf(QStringLiteral("--comic-selftest"));
    if (comicSmokeIndex > 0 && comicSmokeIndex + 1 < app.arguments().size()) {
        album::ComicLibrary comic(root);
        comic.setRootPath(app.arguments().at(comicSmokeIndex + 1));
        qInfo() << "漫画自检: comics" << comic.comics().size();
        if (!comic.comics().isEmpty()) {
            comic.openComic(0);
            qInfo() << "漫画自检: chapters" << comic.chapters().size();
            if (!comic.chapters().isEmpty()) {
                const int raw = comic.chapters().first().toMap()
                                        .value(QStringLiteral("rawIndex")).toInt();
                comic.openChapter(raw);
                qInfo() << "漫画自检: pages" << comic.pages().size();

                // 回归检查：刷新后应保留当前漫画/章节
                comic.refresh();
                qInfo() << "漫画自检: refresh 后 chapters" << comic.chapters().size()
                        << "pages" << comic.pages().size();

                album::ComicImageProvider provider(&comic);
                const QString coverUrl = comic.comics().first().toMap()
                                                 .value(QStringLiteral("coverUrl")).toString();
                QSize imageSize;
                const QImage cover = provider.requestImage(
                    coverUrl.mid(QStringLiteral("image://comic/").size()),
                    &imageSize, QSize(360, 480));
                qInfo() << "漫画自检: cover image" << cover.size() << imageSize;

                if (!comic.pages().isEmpty()) {
                    const QString pageUrl = comic.pages().first().toMap()
                                                    .value(QStringLiteral("url")).toString();
                    const QImage pageImage = provider.requestImage(
                        pageUrl.mid(QStringLiteral("image://comic/").size()),
                        &imageSize, QSize(720, 0));
                    qInfo() << "漫画自检: page image" << pageImage.size() << imageSize;
                }
            }
        }
        return 0;
    }

    // 开发用漫画导入：--comic-import <外部漫画目录>，导入到 <私有根目录>/导入/漫画
    const int comicImportIndex = app.arguments().indexOf(QStringLiteral("--comic-import"));
    if (comicImportIndex > 0 && comicImportIndex + 1 < app.arguments().size()) {
        album::Vault vault(root);
        QString error;
        if (!vault.initialize(&error)) {
            qCritical() << "初始化库失败:" << error;
            return 1;
        }
        if (vault.privateRoot().isEmpty()) {
            qCritical() << "未配置私有根目录";
            return 1;
        }
        album::ComicLibrary comic(root);
        comic.setRootPath(vault.privateRoot() + QStringLiteral("/导入/漫画"));
        QEventLoop loop;
        QObject::connect(&comic, &album::ComicLibrary::importingChanged, &loop, [&comic, &loop]() {
            if (!comic.importing())
                loop.quit();
        });
        QTimer::singleShot(0, &comic, [&comic, &app, comicImportIndex]() {
            comic.importComic(QUrl::fromLocalFile(app.arguments().at(comicImportIndex + 1)));
        });
        QTimer::singleShot(30 * 60 * 1000, &loop, &QEventLoop::quit);
        loop.exec();
        qInfo() << "漫画导入:" << comic.importStatus() << "comics" << comic.comics().size();
        return comic.importStatus().startsWith(QStringLiteral("导入完成")) ? 0 : 1;
    }

    // 开发用音频冒烟：--audio-smoke <音频路径>
    const int audioSmokeIndex = app.arguments().indexOf(QStringLiteral("--audio-smoke"));
    if (audioSmokeIndex > 0 && audioSmokeIndex + 1 < app.arguments().size()) {
        return runAudioSmoke(app, root, app.arguments().at(audioSmokeIndex + 1));
    }

    // 开发用界面冒烟：--ui-smoke <视频路径>，加载 Main.qml 并打开播放器
    const int smokeIndex = app.arguments().indexOf(QStringLiteral("--ui-smoke"));
    if (smokeIndex > 0 && smokeIndex + 1 < app.arguments().size()) {
        return runUiSmoke(app, root, app.arguments().at(smokeIndex + 1));
    }

    // 开发用纯解码：--video-decode <视频路径> [秒数]
    const int decodeIndex = app.arguments().indexOf(QStringLiteral("--video-decode"));
    if (decodeIndex > 0 && decodeIndex + 1 < app.arguments().size()) {
        const int seconds = (decodeIndex + 2 < app.arguments().size())
                                ? app.arguments().at(decodeIndex + 2).toInt()
                                : 20;
        return runVideoDecode(app, root, app.arguments().at(decodeIndex + 1),
                              seconds > 0 ? seconds : 20);
    }

    album::Vault vault(root);
    QString error;
    if (!vault.initialize(&error)) {
        qCritical("初始化库失败：%s", qPrintable(error));
        return 1;
    }

    // 漫画库：与 Android 共用 UUID/JSON 契约；目录固定为 <私有根目录>/导入/漫画
    album::ComicLibrary comic(root);
    const auto applyComicRoot = [&vault, &comic]() {
        const QString root = vault.privateRoot();
        comic.setRootPath(root.isEmpty() ? QString()
                                         : root + QStringLiteral("/导入/漫画"));
        comic.setExportPath(root.isEmpty() ? QString()
                                           : root + QStringLiteral("/导出/漫画"));
    };
    applyComicRoot();
    QObject::connect(&vault, &album::Vault::privateRootChanged, &comic, applyComicRoot);

    // 跨端同步：PC 监听 51234，手机连接后发文件；落盘走 Vault 的入库流程
    album::sync::DeviceSyncServer syncServer(root);
    syncServer.setUnlockedProvider([&vault]() { return vault.unlocked(); });
    syncServer.setImportHandler(
        [&vault](const QString &tempPath, const QString &originName, int type, int *recordId,
                 QString *err) {
            return vault.importIncoming(tempPath, originName, type, recordId, err);
        });
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::logMessage,
                     [](const QString &text) { qInfo("设备同步: %s", qPrintable(text)); });
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::fileReceived,
                     [](const QString &name, int type, qint64 size, int recordId) {
                         qInfo("设备同步: 已入库 %s (%lld 字节, type=%d, id=%d)",
                               qPrintable(name), static_cast<long long>(size), type, recordId);
                     });
    // 发送结果直接复用库里的提示条，P0-8 再做进度面板
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::sendStarted,
                     [&vault](const QString &name) {
                         vault.setNoticeExternally(QStringLiteral("正在等待手机接受：") + name);
                     });
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::sendFinished,
                     [&vault](bool ok, const QString &message) {
                         vault.setNoticeExternally(ok ? message
                                                      : QStringLiteral("发送失败：") + message);
                     });
    // 漫画同步（整库/整部/选中章节）：ComicLibrary 先打包成 zip，再走同一个文件传输通道（type=4）
    QObject::connect(&comic, &album::ComicLibrary::packageReady,
                     [&syncServer](const QString &zipPath, const QString &originName,
                                   const QString &mode, int remaining) {
                         if (!syncServer.sendFileEx(zipPath, originName,
                                                    album::sync::kTypeComicPackage, mode,
                                                    remaining)) {
                             qWarning("漫画同步包发送失败");
                         }
                     });
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::sendFinished,
                     [&comic](bool ok, const QString &message) {
                         comic.finishSync(ok, message);
                     });
    // 数据已全部送达：界面就当"传输完成"，剩下等手机解压/写盘（再回 RESULT 收尾）
    QObject::connect(&syncServer, &album::sync::DeviceSyncServer::transferDone,
                     [&vault, &comic](const QString &originName) {
                         comic.onTransferDone();
                         vault.setNoticeExternally(
                             QStringLiteral("传输完成，手机正在导入：") + originName);
                     });
    if (syncServer.start())
        qInfo("设备同步已开启，配对码 %s", qPrintable(syncServer.pairingCode()));
    else
        qWarning("设备同步监听失败（端口可能被占用）");

    // P0-8：UDP 自动发现，让手机不用手输 IP 就能找到这台电脑
    album::sync::DeviceDiscovery discovery(syncServer.selfDevId(), syncServer.selfName(),
                                           syncServer.port());
    QObject::connect(&discovery, &album::sync::DeviceDiscovery::logMessage,
                     [](const QString &text) { qInfo("设备发现: %s", qPrintable(text)); });
    if (syncServer.isListening())
        discovery.start();

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("thumb"), new album::ThumbProvider(&vault));
    engine.addImageProvider(QStringLiteral("comic"), new album::ComicImageProvider(&comic));
    engine.rootContext()->setContextProperty(QStringLiteral("vault"), &vault);
    engine.rootContext()->setContextProperty(QStringLiteral("deviceSync"), &syncServer);
    engine.rootContext()->setContextProperty(QStringLiteral("comic"), &comic);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));

    if (engine.rootObjects().isEmpty())
        return 2;

    return app.exec();
}
