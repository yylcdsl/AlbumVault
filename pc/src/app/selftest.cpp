#include "app/selftest.h"

#include "core/comiclibrary.h"
#include "core/devicesync/devicesyncserver.h"
#include "core/devicesync/discovery.h"
#include "core/devicesync/pairingcrypto.h"
#include "core/devicesync/peerstore.h"
#include "core/devicesync/protocol.h"
#include "core/namingrule.h"
#include "core/syncfolderdetector.h"
#include "core/vaultmanager.h"
#include "data/database.h"
#include "data/privatefiledao.h"
#include "viewmodel/vault.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QEventLoop>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QPageSize>
#include <QPainter>
#include <QTextStream>
#include <QThread>
#include <QUdpSocket>
#include <QUrl>
#include <QVariantList>

#include <private/qzipreader_p.h>

#ifdef ALBUM_HAVE_QTPDF
#include <QPdfDocument>
#include <QPdfWriter>
#endif

namespace album {

namespace {

int g_failed = 0;
QTextStream *g_out = nullptr;

void check(bool condition, const QString &what)
{
    if (!g_out)
        return;
    if (condition) {
        *g_out << "  [ok]   " << what << "\n";
    } else {
        ++g_failed;
        *g_out << "  [FAIL] " << what << "\n";
    }
    // 崩溃排查：自检中途异常退出时也要能看到进行到哪一项
    g_out->flush();
}

// 自检用的同步客户端：模拟手机侧握手
class TestPeerClient
{
public:
    QTcpSocket socket;
    QByteArray buffer;
    quint32 seq = 1;
    QString error;
    quint16 code = 0;

    bool connectTo(quint16 port)
    {
        socket.connectToHost(QHostAddress::LocalHost, port);
        return socket.waitForConnected(3000);
    }

    bool send(quint8 type, const QByteArray &payload, const QByteArray *key)
    {
        return sync::FrameCodec::write(&socket, type, seq++, payload, key, &error);
    }

    bool waitFrame(const QByteArray *key, sync::Frame *frame, int timeoutMs = 4000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            // 服务端与客户端同线程，必须让事件循环转起来
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            buffer.append(socket.readAll());
            const sync::FrameCodec::ParseResult result =
                sync::FrameCodec::parseBuffer(&buffer, key, frame, &error, &code);
            if (result == sync::FrameCodec::ParseResult::Ok)
                return true;
            if (result == sync::FrameCodec::ParseResult::Error)
                return false;
            QThread::msleep(5);
        }
        error = QStringLiteral("等待帧超时");
        return false;
    }
};

} // namespace

int runSelfTest(const QString &baseDir, const QString &logPath)
{
    // Windows 的 GUI 子系统没有 stdout，自检结果必须落盘
    QDir().mkpath(QFileInfo(logPath).absolutePath());
    QFile logFile(logPath);
    if (!logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return -1;

    QTextStream ts(&logFile);
    g_out = &ts;
    g_failed = 0;

    *g_out << "== AlbumQt 自检 ==\n";
    *g_out << "工作目录: " << baseDir << "\n";

    const QString workDir = baseDir + QStringLiteral("/selftest");
    QDir(workDir).removeRecursively();
    QDir().mkpath(workDir);

    // ---------------- 命名规则 ----------------
    *g_out << "\n[命名规则]\n";
    const QString img = NamingRule::makeBlobName(NamingRule::TypeImage, QStringLiteral("a.jpg"));
    const QString vid = NamingRule::makeBlobName(NamingRule::TypeVideo, QStringLiteral("b.mp4"));
    const QString pdf = NamingRule::makeBlobName(NamingRule::TypeDoc, QStringLiteral("c.pdf"));
    const QString md  = NamingRule::makeBlobName(NamingRule::TypeDoc, QStringLiteral("d.md"));
    const QString txt = NamingRule::makeBlobName(NamingRule::TypeDoc, QStringLiteral("e.txt"));

    check(img.endsWith(NamingRule::SuffixImage), QStringLiteral("图片 -> .image.private"));
    check(vid.endsWith(NamingRule::SuffixVideo), QStringLiteral("视频 -> .video.private"));
    check(pdf.endsWith(NamingRule::SuffixPdf), QStringLiteral("pdf -> .pdf.private"));
    check(md.endsWith(NamingRule::SuffixMd), QStringLiteral("md -> .md.private"));
    check(txt.endsWith(NamingRule::SuffixText), QStringLiteral("txt -> .text.private"));
    check(NamingRule::typeForPrivateName(img) == NamingRule::TypeImage, QStringLiteral("反推类型：图片"));
    check(NamingRule::typeForPrivateName(pdf) == NamingRule::TypeDoc, QStringLiteral("反推类型：文档"));
    check(NamingRule::typeForPrivateName(QStringLiteral("photo.jpg")) == NamingRule::TypeUnknown,
          QStringLiteral("普通文件名不算私密文件"));
    check(NamingRule::detectSourceType(QStringLiteral("x.MP4")) == NamingRule::TypeVideo,
          QStringLiteral("扩展名判定大小写不敏感"));

    // ---------------- 口令 ----------------
    *g_out << "\n[口令与库文件]\n";
    VaultManager mgr(workDir + QStringLiteral("/vault_pwd"));
    QString err;
    check(mgr.initialize(&err), QStringLiteral("初始化库目录: ") + err);
    check(!mgr.hasPassword(), QStringLiteral("新库没有口令"));
    check(mgr.setPassword(QStringLiteral("unit-test-pwd")), QStringLiteral("设置口令"));
    check(mgr.hasPassword(), QStringLiteral("口令已写入"));
    check(mgr.verifyPassword(QStringLiteral("unit-test-pwd")), QStringLiteral("正确口令通过"));
    check(!mgr.verifyPassword(QStringLiteral("wrong-pwd")), QStringLiteral("错误口令拒绝"));
    check(mgr.failedCount() == 1, QStringLiteral("失败计数 +1"));
    check(mgr.verifyPassword(QStringLiteral("unit-test-pwd")), QStringLiteral("失败后可再次正确解锁"));
    check(mgr.failedCount() == 0, QStringLiteral("成功后失败计数归零"));

    VaultManager mgr2(workDir + QStringLiteral("/vault_pwd"));
    check(mgr2.initialize(&err), QStringLiteral("重新打开库: ") + err);
    check(mgr2.verifyPassword(QStringLiteral("unit-test-pwd")), QStringLiteral("重开后口令仍有效"));
    check(QFileInfo::exists(workDir + QStringLiteral("/vault_pwd/vault.json")),
          QStringLiteral("vault.json 已生成"));

    // ---------------- 数据库 ----------------
    *g_out << "\n[数据库与 DAO]\n";
    Database db;
    check(db.open(workDir + QStringLiteral("/album.db"), &err),
          QStringLiteral("打开 SQLite: ") + err);
    PrivateFileDao dao(db.handle());

    PrivateFile rec;
    rec.blobName = img;
    rec.dir = workDir + QStringLiteral("/media");
    rec.type = NamingRule::TypeImage;
    rec.status = 1;
    rec.originName = QStringLiteral("假期.jpg");
    rec.size = 3 * 1024 * 1024;
    rec.mtime = QDateTime::currentMSecsSinceEpoch();
    rec.createdAt = QDateTime::currentMSecsSinceEpoch();
    check(dao.insert(rec, &err), QStringLiteral("插入记录: ") + err);
    check(rec.id > 0, QStringLiteral("拿到自增 id"));
    check(dao.containsBlob(img), QStringLiteral("blob 唯一性查询"));
    check(dao.count(NamingRule::TypeImage, 1) == 1, QStringLiteral("按类型统计"));
    check(dao.totalSize(NamingRule::TypeImage, 1) == rec.size, QStringLiteral("按类型汇总大小"));

    bool ok = false;
    const PrivateFile fetched = dao.fetchById(rec.id, &ok);
    check(ok && fetched.originName == QStringLiteral("假期.jpg"), QStringLiteral("按 id 取回"));
    check(fetched.dir == rec.dir, QStringLiteral("目录字段完整"));

    check(dao.updateOriginName(rec.id, QStringLiteral("改名后.jpg")), QStringLiteral("改显示名"));
    check(dao.fetchById(rec.id, &ok).originName == QStringLiteral("改名后.jpg"),
          QStringLiteral("显示名已更新"));

    check(dao.updateMeta(rec.id, 6000, 1920, 1080, true), QStringLiteral("更新元数据"));
    PrivateFile meta = dao.fetchById(rec.id, &ok);
    check(ok && meta.width == 1920 && meta.hasThumb, QStringLiteral("元数据已写入"));

    check(dao.updateMissing(rec.id, true), QStringLiteral("标记离线"));
    check(dao.fetchById(rec.id, &ok).missing, QStringLiteral("离线标记可读回"));
    check(dao.updateMissing(rec.id, false), QStringLiteral("清除离线标记"));

    check(dao.setStatus(rec.id, 0, QDateTime::currentMSecsSinceEpoch()), QStringLiteral("移入回收站"));
    check(dao.fetch(NamingRule::TypeImage, 1).isEmpty(), QStringLiteral("回收站后不在正常列表"));
    check(dao.fetch(NamingRule::TypeImage, 0).size() == 1, QStringLiteral("回收站里查到 1 条"));
    check(dao.setStatus(rec.id, 1, 0), QStringLiteral("从回收站恢复"));

    check(dao.remove(rec.id), QStringLiteral("删除记录"));
    check(!dao.containsBlob(img), QStringLiteral("删除后不可查"));

    // ---------------- 同步盘检测 ----------------
    *g_out << "\n[同步盘检测]\n";
    check(SyncFolderDetector::clientForDir(QStringLiteral("C:/Users/x/OneDrive/照片"))
              == QStringLiteral("OneDrive"),
          QStringLiteral("识别 OneDrive 路径"));
    check(SyncFolderDetector::clientForDir(QStringLiteral("D:/其他/坚果云/相册"))
              == QStringLiteral("坚果云"),
          QStringLiteral("识别坚果云路径"));
    check(SyncFolderDetector::clientForDir(QStringLiteral("D:/普通目录/照片")).isEmpty(),
          QStringLiteral("普通目录不误报"));
    const QStringList hits = SyncFolderDetector::detect(
        { QStringLiteral("D:/OneDrive/a.jpg"), QStringLiteral("D:/OneDrive/b.jpg"),
          QStringLiteral("D:/普通/c.jpg") });
    check(hits.size() == 1, QStringLiteral("同一目录只报一次"));

    // ---------------- 置顶排序 ----------------
    *g_out << "\n[置顶排序]\n";
    {
        auto rec = [](int id, const QString &name) {
            PrivateFile f;
            f.id = id;
            f.originName = name;
            f.type = NamingRule::TypeImage;
            f.status = 1;
            return f;
        };
        const QVector<PrivateFile> rows = { rec(3, QStringLiteral("a.jpg")),
                                            rec(2, QStringLiteral("b.jpg")),
                                            rec(1, QStringLiteral("c.jpg")) };
        const QVector<PrivateFile> ordered =
            Vault::orderByPins({ QStringLiteral("c.jpg"), QStringLiteral("a.jpg") }, rows);
        check(ordered.size() == rows.size(), QStringLiteral("排序后条数不变"));
        check(ordered.at(0).originName == QStringLiteral("c.jpg")
                  && ordered.at(1).originName == QStringLiteral("a.jpg")
                  && ordered.at(2).originName == QStringLiteral("b.jpg"),
              QStringLiteral("置顶项按置顶顺序排在最前"));
        check(Vault::orderByPins({}, rows).at(0).originName == QStringLiteral("a.jpg"),
              QStringLiteral("没有置顶时保持原顺序"));
        check(Vault::orderByPins({ QStringLiteral("不存在.jpg") }, rows).size() == rows.size(),
              QStringLiteral("失效的置顶名不影响列表"));
    }

    // ---------------- 端到端：真实文件导入 -> 改名 -> 缩略图 -> 导出 ----------------
    *g_out << "\n[端到端：导入与导出]\n";
    {
        const QString e2eDir = workDir + QStringLiteral("/e2e");
        QDir().mkpath(e2eDir);

        Vault vault(e2eDir + QStringLiteral("/vault"));
        QString e2eErr;
        check(vault.initialize(&e2eErr), QStringLiteral("Vault 初始化: ") + e2eErr);
        check(vault.setupPassword(QStringLiteral("e2e-pwd")), QStringLiteral("设置口令并进入"));
        check(vault.unlocked(), QStringLiteral("设置口令后已解锁"));

        // 造一张真实图片
        const QString sourcePath = e2eDir + QStringLiteral("/photo.png");
        QImage img(64, 48, QImage::Format_ARGB32);
        img.fill(QColor(40, 120, 220));
        check(img.save(sourcePath, "PNG"), QStringLiteral("生成测试图片"));

        const QStringList inputs{ sourcePath };
        check(vault.importPaths(inputs), QStringLiteral("导入图片（改名）"));

        // 原文件名应消失，目录里应出现一个 .image.private
        check(!QFileInfo::exists(sourcePath), QStringLiteral("原文件名不再存在"));
        const QStringList privates =
            QDir(e2eDir).entryList(QStringList() << QStringLiteral("*") + NamingRule::SuffixImage,
                                   QDir::Files);
        check(privates.size() == 1, QStringLiteral("目录里有 1 个 .image.private"));
        check(vault.files()->rowCount() == 1, QStringLiteral("列表里有 1 条记录"));

        const PrivateFile *row = vault.files()->recordAt(0);
        check(row && row->originName == QStringLiteral("photo.png"), QStringLiteral("显示名是原文件名"));
        check(row && row->dir == QDir(e2eDir).absolutePath(), QStringLiteral("目录字段等于原目录"));
        check(row && QFileInfo::exists(row->filePath()), QStringLiteral("物理文件路径可访问"));

        // 缩略图是异步任务，需要转一会儿事件循环
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 3000) {
            QCoreApplication::processEvents();
            const PrivateFile *r = vault.files()->recordAt(0);
            if (r && r->hasThumb)
                break;
            QThread::msleep(20);
        }

        const PrivateFile *rowAfterThumb = vault.files()->recordAt(0);
        check(rowAfterThumb && rowAfterThumb->hasThumb, QStringLiteral("缩略图生成完成"));
        const QString thumbPath = e2eDir + QStringLiteral("/vault/.cache/")
                                  + (rowAfterThumb
                                         ? rowAfterThumb->blobName.section(QLatin1Char('.'), 0, 0)
                                         : QString())
                                  + QStringLiteral(".webp");
        check(QFileInfo::exists(thumbPath), QStringLiteral("缩略图文件已落盘"));

        // 导出：进编辑态选中后固定导出到 <库目录>/导出
        vault.enterEditMode();
        vault.toggleSelect(rowAfterThumb->id);
        check(vault.selectedCount() == 1, QStringLiteral("选中 1 条"));
        check(vault.restoreSelected(), QStringLiteral("导出到固定目录"));
        const QString exported = e2eDir + QStringLiteral("/vault/导出/图片/photo.png");
        check(QFileInfo::exists(exported), QStringLiteral("导出文件已落到 导出 目录"));
        check(!QFileInfo::exists(sourcePath), QStringLiteral("不再写回原路径"));
        check(vault.files()->rowCount() == 0, QStringLiteral("记录已移除"));
        check(QDir(e2eDir).entryList(QStringList() << QStringLiteral("*") + NamingRule::SuffixImage,
                                     QDir::Files).isEmpty(),
              QStringLiteral("不再有 .image.private"));

        vault.lock();
        check(!vault.unlocked(), QStringLiteral("锁屏后回到未解锁"));
    }

    // ---------------- 私有根目录：创建私密子目录与固定导出目录并迁移 ----------------
    *g_out << "\n[私有根目录配置]\n";
    {
        const QString prCase = workDir + QStringLiteral("/private_root_case");
        const QString incoming = prCase + QStringLiteral("/incoming");
        QDir().mkpath(incoming);

        Vault vault(prCase + QStringLiteral("/vault"));
        QString prErr;
        check(vault.initialize(&prErr), QStringLiteral("私有根目录 Vault 初始化: ") + prErr);
        check(vault.setupPassword(QStringLiteral("pr-pwd")), QStringLiteral("私有根目录设置口令"));

        const QString firstPath = incoming + QStringLiteral("/first.png");
        QImage first(48, 32, QImage::Format_ARGB32);
        first.fill(QColor(200, 80, 40));
        check(first.save(firstPath, "PNG"), QStringLiteral("生成迁移测试图片"));
        check(vault.importPaths({firstPath}), QStringLiteral("导入迁移测试图片"));

        const QString root = prCase + QStringLiteral("/library");
        // 模拟旧版布局：根目录下已经有 图片/ 目录和用户文件
        QDir().mkpath(root + QStringLiteral("/图片"));
        QFile oldLayoutFile(root + QStringLiteral("/图片/旧布局.txt"));
        check(oldLayoutFile.open(QIODevice::WriteOnly), QStringLiteral("生成旧布局文件"));
        oldLayoutFile.write("old-layout");
        oldLayoutFile.close();

        check(vault.configurePrivateRoot(QUrl::fromLocalFile(root)),
              QStringLiteral("配置私有根目录"));
        check(vault.privateRoot() == QDir(root).absolutePath(),
              QStringLiteral("私有根目录已保存"));

        const QStringList subs{QStringLiteral("导入"),
                               QStringLiteral("导入/图片"), QStringLiteral("导入/视频"),
                               QStringLiteral("导入/文档"), QStringLiteral("导入/漫画"),
                               QStringLiteral("导出"),
                               QStringLiteral("导出/图片"), QStringLiteral("导出/视频"),
                               QStringLiteral("导出/文档"), QStringLiteral("导出/漫画")};
        for (const QString &sub : subs) {
            check(QFileInfo(QDir(root).filePath(sub)).isDir(),
                  QStringLiteral("创建子目录: ") + sub);
        }
        check(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("图片"))),
              QStringLiteral("旧根目录 图片/ 已移走"));
        check(QFileInfo::exists(
                  QDir(root).filePath(QStringLiteral("导入/图片/旧布局.txt"))),
              QStringLiteral("旧布局文件已迁入 导入/图片/"));

        const PrivateFile *moved = vault.files()->recordAt(0);
        check(moved && moved->dir == QDir(root).filePath(QStringLiteral("导入/图片")),
              QStringLiteral("旧图片目录已迁移到 导入/图片/"));
        check(moved && QFileInfo::exists(moved->filePath()),
              QStringLiteral("迁移后文件可访问"));
        check(QDir(incoming).entryList(
                  QStringList() << QStringLiteral("*") + NamingRule::SuffixImage,
                  QDir::Files).isEmpty(),
              QStringLiteral("原目录不再残留私密图片"));

        const QString secondPath = incoming + QStringLiteral("/second.png");
        QImage second(32, 32, QImage::Format_ARGB32);
        second.fill(QColor(40, 180, 120));
        check(second.save(secondPath, "PNG"), QStringLiteral("生成新导入测试图片"));
        check(vault.importPaths({secondPath}), QStringLiteral("配置后导入新图片"));
        check(vault.files()->rowCount() == 2, QStringLiteral("新图片已入库"));
        const PrivateFile *secondRow = vault.files()->recordAt(0);
        check(secondRow && secondRow->dir == QDir(root).filePath(QStringLiteral("导入/图片")),
              QStringLiteral("新导入直接落到 导入/图片/"));

        vault.lock();
    }

    // ---------------- TXT 原文编辑与保存 ----------------
    *g_out << "\n[TXT 编辑保存]\n";
    {
        const QString txtDir = workDir + QStringLiteral("/txt");
        QDir().mkpath(txtDir);

        Vault vault(txtDir + QStringLiteral("/vault"));
        QString txtErr;
        check(vault.initialize(&txtErr), QStringLiteral("TXT Vault 初始化: ") + txtErr);
        check(vault.setupPassword(QStringLiteral("txt-pwd")), QStringLiteral("TXT 设置口令"));

        const QString txtPath = txtDir + QStringLiteral("/笔记.txt");
        const QString original = QStringLiteral("第一行\n<tag> & 中文内容\n");
        QFile source(txtPath);
        check(source.open(QIODevice::WriteOnly), QStringLiteral("生成 TXT 测试文件"));
        source.write(original.toUtf8());
        source.close();

        check(vault.importPaths({ txtPath }), QStringLiteral("导入 TXT"));
        vault.switchType(vault.typeDoc());
        const PrivateFile *txtRow = vault.files()->recordAt(0);
        check(txtRow && txtRow->blobName.endsWith(NamingRule::SuffixText),
              QStringLiteral("TXT 使用 .text.private"));
        check(txtRow && vault.docText(txtRow->id) == original,
              QStringLiteral("编辑接口读出未转义原文"));

        const QString updated = original + QStringLiteral("追加一行：保存成功\n");
        check(txtRow && vault.saveDocText(txtRow->id, updated), QStringLiteral("保存 TXT 修改"));
        check(txtRow && vault.docText(txtRow->id) == updated,
              QStringLiteral("重新读取得到修改后的内容"));
        const PrivateFile *savedRow = vault.files()->recordAt(0);
        check(savedRow && savedRow->size == updated.toUtf8().size(),
              QStringLiteral("数据库文件大小同步更新"));
        check(savedRow && QFileInfo::exists(savedRow->filePath()),
              QStringLiteral("保存后私密文件仍在原路径"));
        check(!QFileInfo::exists(txtPath), QStringLiteral("编辑不会生成明文 TXT 副本"));
    }

    // ---------------- PDF 预览链路（有 Qt PDF 时才跑） ----------------
#ifdef ALBUM_HAVE_QTPDF
    *g_out << "\n[PDF 预览]\n";
    {
        const QString pdfDir = workDir + QStringLiteral("/pdf");
        QDir().mkpath(pdfDir);

        Vault vault(pdfDir + QStringLiteral("/vault"));
        QString pdfErr;
        check(vault.initialize(&pdfErr), QStringLiteral("Vault 初始化: ") + pdfErr);
        check(vault.setupPassword(QStringLiteral("pdf-pwd")), QStringLiteral("设置口令"));

        // 用 QPdfWriter 造一份真的 PDF（1 页 A4）
        const QString pdfPath = pdfDir + QStringLiteral("/report.pdf");
        {
            QPdfWriter writer(pdfPath);
            writer.setPageSize(QPageSize(QPageSize::A4));
            QPainter painter(&writer);
            painter.drawText(200, 300, QStringLiteral("AlbumQt PDF selftest"));
            painter.end();
        }
        check(QFileInfo::exists(pdfPath), QStringLiteral("生成测试 PDF"));

        check(vault.importPaths({ pdfPath }), QStringLiteral("导入 PDF（改名）"));
        // 列表按类型过滤，PDF 属文档，先切到文档页
        vault.switchType(vault.typeDoc());
        const PrivateFile *pdfRow = vault.files()->recordAt(0);
        check(pdfRow && pdfRow->type == NamingRule::TypeDoc, QStringLiteral("PDF 归入文档类型"));
        check(pdfRow && pdfRow->blobName.endsWith(NamingRule::SuffixPdf),
              QStringLiteral("后缀是 .pdf.private"));
        check(pdfRow && vault.recordInfo(pdfRow->id).value(QStringLiteral("isPdf")).toBool(),
              QStringLiteral("recordInfo 标记 isPdf"));
        check(vault.pdfAvailable(), QStringLiteral("pdfAvailable == true"));

        // 用 Qt PDF 直接读 .private 里的内容（PDF 只认内容不认扩展名）
        QPdfDocument doc;
        if (pdfRow)
            doc.load(pdfRow->filePath());
        check(doc.status() == QPdfDocument::Status::Ready, QStringLiteral("QPdfDocument 加载成功"));
        check(doc.pageCount() == 1, QStringLiteral("页数 = 1"));
        const QImage pageImage = doc.render(0, QSize(300, 420));
        check(!pageImage.isNull(), QStringLiteral("首页渲染出图"));
    }
#else
    *g_out << "\n[PDF 预览]\n";
    check(true, QStringLiteral("当前构建未带 Qt PDF，跳过"));
#endif

    // ---------------- 视频：导入后能否真解码 ----------------
    *g_out << "\n[视频解码]\n";
    {
        const QString sample = qEnvironmentVariable("ALBUMQT_TEST_VIDEO").trimmed();
        if (sample.isEmpty() || !QFileInfo::exists(sample)) {
            check(true, QStringLiteral("未设置 ALBUMQT_TEST_VIDEO，跳过视频解码用例"));
        } else {
            const QString vidDir = workDir + QStringLiteral("/video");
            QDir().mkpath(vidDir);

            Vault vault(vidDir + QStringLiteral("/vault"));
            QString vidErr;
            check(vault.initialize(&vidErr), QStringLiteral("Vault 初始化: ") + vidErr);
            check(vault.setupPassword(QStringLiteral("video-pwd")), QStringLiteral("设置口令"));

            const QString copyPath = vidDir + QStringLiteral("/clip.mp4");
            check(QFile::copy(sample, copyPath), QStringLiteral("准备测试视频"));

            check(vault.importPaths({ copyPath }), QStringLiteral("导入视频（改名）"));
            vault.switchType(vault.typeVideo());

            const PrivateFile *videoRow = vault.files()->recordAt(0);
            check(videoRow && videoRow->blobName.endsWith(NamingRule::SuffixVideo),
                  QStringLiteral("后缀是 .video.private"));

            // MediaProbe 是异步的：等它用 QMediaPlayer 打开改名后的文件并抓到首帧
            QElapsedTimer videoTimer;
            videoTimer.start();
            while (videoTimer.elapsed() < 8000) {
                QCoreApplication::processEvents();
                const PrivateFile *r = vault.files()->recordAt(0);
                if (r && (r->durationMs > 0 || r->hasThumb))
                    break;
                QThread::msleep(20);
            }

            const PrivateFile *probed = vault.files()->recordAt(0);
            check(probed && probed->durationMs > 0,
                  QStringLiteral("探测到时长（说明改名后的视频真被解码了）"));
            check(probed && probed->width > 0 && probed->height > 0,
                  QStringLiteral("探测到分辨率"));
            check(probed && probed->hasThumb, QStringLiteral("首帧缩略图已生成"));
            check(probed && QFileInfo::exists(probed->filePath()),
                  QStringLiteral("物理路径仍可访问"));

            // 列表模式要显示「分辨率 + 时长」，模型必须把这几个角色暴露给 QML
            const QVariant widthRole = vault.files()->data(vault.files()->index(0), VaultListModel::WidthRole);
            const QVariant heightRole = vault.files()->data(vault.files()->index(0), VaultListModel::HeightRole);
            const QVariant durationRole = vault.files()->data(vault.files()->index(0), VaultListModel::DurationRole);
            check(widthRole.toInt() > 0 && heightRole.toInt() > 0,
                  QStringLiteral("列表模型暴露分辨率角色"));
            check(durationRole.toInt() > 0, QStringLiteral("列表模型暴露时长角色"));
        }
    }

    // ---------------- 跨端同步协议 ----------------
    *g_out << "\n[跨端同步协议]\n";
    {
        QByteArray key(32, '\0');
        for (int i = 0; i < 32; ++i)
            key[i] = static_cast<char>(i);

        const QByteArray payload = QByteArrayLiteral("hello album");

        const QByteArray header = sync::FrameCodec::buildHeader(
            sync::msg::kOffer, sync::frame_flag::kHasTag, 1, quint32(payload.size()));
        check(sync::PairingCrypto::hex(header)
                  == QStringLiteral("414c425301100001000000010000000b"),
              QStringLiteral("帧头字节与 P0-1 向量一致"));

        check(sync::PairingCrypto::hex(sync::PairingCrypto::hmacSha256(key, header + payload))
                  == QStringLiteral(
                      "42b7e7130cc22d4073b3985838ce27c9c269366320d30a7ddfd48c9a2fc2fdf9"),
              QStringLiteral("帧 HMAC 与向量一致"));

        check(sync::PairingCrypto::hex(sync::PairingCrypto::sha256(payload))
                  == QStringLiteral(
                      "23177c4e745ade0cd867107dbf6f7cdf20a30b2cd24425cc2d093d6b68670956"),
              QStringLiteral("SHA-256 与向量一致"));

        const QString devA = QStringLiteral("a1b2c3d4-0000-0000-0000-000000000001");
        const QString devB = QStringLiteral("b1b2c3d4-0000-0000-0000-000000000002");
        const QByteArray longKey =
            sync::PairingCrypto::longTermKey(QStringLiteral("123456"), devA, devB);
        check(sync::PairingCrypto::hex(longKey)
                  == QStringLiteral(
                      "ee3e33a606c7bcc211cd6800171b1cb75aafe3c4c617d64464d89534dba9758e"),
              QStringLiteral("长期密钥与向量一致"));
        check(sync::PairingCrypto::longTermKey(QStringLiteral("123456"), devB, devA) == longKey,
              QStringLiteral("dev_id 顺序无关"));

        const QString cnonce = QStringLiteral("000102030405060708090a0b0c0d0e0f");
        const QString snonce = QStringLiteral("101112131415161718191a1b1c1d1e1f");
        check(sync::PairingCrypto::hex(sync::PairingCrypto::authProof(longKey, cnonce, snonce))
                  == QStringLiteral(
                      "791a946dcdd263f3c96f0f1237ea1eae20a9d959eb2c1065634d042d12e441e9"),
              QStringLiteral("AUTH 证明与向量一致"));

        // 帧往返
        QBuffer buffer;
        buffer.open(QIODevice::ReadWrite);
        QString frameErr;
        check(sync::FrameCodec::write(&buffer, sync::msg::kOffer, 7, payload, &key, &frameErr),
              QStringLiteral("写带 tag 的帧: ") + frameErr);
        buffer.seek(0);
        sync::Frame frame;
        quint16 code = 0;
        check(sync::FrameCodec::read(&buffer, &key, &frame, &frameErr, &code),
              QStringLiteral("读帧: ") + frameErr);
        check(frame.type == sync::msg::kOffer && frame.seq == 7 && frame.hasTag(),
              QStringLiteral("帧字段还原"));
        check(frame.payload == payload, QStringLiteral("payload 还原"));

        // 篡改 payload 必须被拒绝
        QByteArray tampered = buffer.data();
        tampered[sync::kHeaderSize] =
            static_cast<char>(tampered.at(sync::kHeaderSize) ^ 0x01);
        QBuffer tamperedBuffer(&tampered);
        tamperedBuffer.open(QIODevice::ReadOnly);
        sync::Frame badFrame;
        code = 0;
        check(!sync::FrameCodec::read(&tamperedBuffer, &key, &badFrame, &frameErr, &code),
              QStringLiteral("篡改 payload 被拒绝"));
        check(code == sync::error_code::kAuthFailed, QStringLiteral("错误码 = AUTH_FAILED"));

        // 无 tag 帧（HELLO）
        QBuffer plainBuffer;
        plainBuffer.open(QIODevice::ReadWrite);
        check(sync::FrameCodec::write(&plainBuffer, sync::msg::kHello, 1, payload, nullptr,
                                      &frameErr),
              QStringLiteral("写无 tag 帧"));
        plainBuffer.seek(0);
        sync::Frame plainFrame;
        check(sync::FrameCodec::read(&plainBuffer, nullptr, &plainFrame, &frameErr, &code)
                  && !plainFrame.hasTag(),
              QStringLiteral("无 tag 帧可读且不带 tag"));

        // JSON 往返
        const QByteArray offerBytes = sync::messages::offer(
            QStringLiteral("0123456789abcdef0123456789abcdef"), QStringLiteral("测试.mp4"), 2,
            123456789LL, QStringLiteral("deadbeef"), 1700000000000LL, devA);
        bool jsonOk = false;
        const QJsonObject offerObj = sync::messages::parse(offerBytes, &jsonOk);
        check(jsonOk, QStringLiteral("OFFER JSON 可解析"));
        check(offerObj.value(QStringLiteral("origin_name")).toString()
                  == QStringLiteral("测试.mp4"),
              QStringLiteral("中文文件名往返"));
        check(qint64(offerObj.value(QStringLiteral("size")).toDouble()) == 123456789LL,
              QStringLiteral("文件大小往返"));
    }

    // ---------------- 跨端同步服务端 ----------------
    *g_out << "\n[跨端同步服务端]\n";
    {
        const QString syncRoot = baseDir + QStringLiteral("/sync_selftest");
        // 每次自检都从干净的目录开始：接收库会在里面落文件与数据库
        QDir(syncRoot).removeRecursively();
        QDir().mkpath(syncRoot);

        sync::DeviceSyncServer server(syncRoot);
        // 自动接收是用户开关，可能被真实设置在别的运行里打开；
        // 这组用例验证的是“逐个确认”的流程，先强制关闭
        server.setAutoAccept(false);
        server.setPairingCodeForTest(QStringLiteral("123456"));
        check(server.start(0), QStringLiteral("服务端开始监听"));
        const quint16 port = server.port();
        check(port != 0, QStringLiteral("取到监听端口 %1").arg(port));
        check(!server.selfDevId().isEmpty(), QStringLiteral("本机 dev_id 已生成"));

        const QString serverDev = server.selfDevId();
        const QString clientDev = QStringLiteral("c1d2e3f4-0000-0000-0000-000000000009");
        const QString clientName = QStringLiteral("测试手机");
        QByteArray pairedKey;

        // 1) 错误配对码必须被拒绝
        {
            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("错误配对码: 建立连接"));
            const QString cnonce = sync::PairingCrypto::randomHex(16);
            check(client.send(sync::msg::kHello,
                              sync::messages::hello(clientDev, clientName, cnonce), nullptr),
                  QStringLiteral("发送 HELLO"));

            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kHelloAck,
                  QStringLiteral("收到 HELLO_ACK"));
            const QJsonObject ack = sync::messages::parse(frame.payload);
            const QString snonce = ack.value(QStringLiteral("nonce")).toString();
            check(snonce.size() == 32, QStringLiteral("HELLO_ACK 带 32 字符 nonce"));
            check(ack.value(QStringLiteral("need_pair")).toBool(),
                  QStringLiteral("未配对设备 need_pair=true"));

            const QByteArray badKey =
                sync::PairingCrypto::longTermKey(QStringLiteral("000000"), clientDev, serverDev);
            check(client.send(sync::msg::kPairReq,
                              sync::messages::pairReq(
                                  clientDev,
                                  sync::PairingCrypto::hex(
                                      sync::PairingCrypto::pairProof(badKey, cnonce, snonce))),
                              &badKey),
                  QStringLiteral("发送错误配对码的 PAIR_REQ"));
            check(client.waitFrame(&badKey, &frame) && frame.type == sync::msg::kError,
                  QStringLiteral("错误配对码被拒绝"));
            check(sync::messages::parse(frame.payload)
                          .value(QStringLiteral("error_code"))
                          .toInt()
                      == sync::error_code::kAuthFailed,
                  QStringLiteral("错误码 = AUTH_FAILED"));
            check(server.pairedPeerCount() == 0, QStringLiteral("错误配对不写入设备表"));
        }

        // 2) 正确配对码：配对成功并落盘
        {
            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("配对: 建立连接"));
            const QString cnonce = sync::PairingCrypto::randomHex(16);
            check(client.send(sync::msg::kHello,
                              sync::messages::hello(clientDev, clientName, cnonce), nullptr),
                  QStringLiteral("配对: 发送 HELLO"));

            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kHelloAck,
                  QStringLiteral("配对: 收到 HELLO_ACK"));
            const QString snonce =
                sync::messages::parse(frame.payload).value(QStringLiteral("nonce")).toString();

            pairedKey = sync::PairingCrypto::longTermKey(QStringLiteral("123456"), clientDev,
                                                         serverDev);
            check(client.send(sync::msg::kPairReq,
                              sync::messages::pairReq(
                                  clientDev,
                                  sync::PairingCrypto::hex(sync::PairingCrypto::pairProof(
                                      pairedKey, cnonce, snonce))),
                              &pairedKey),
                  QStringLiteral("配对: 发送正确的 PAIR_REQ"));

            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kPairOk,
                  QStringLiteral("配对: 收到 PAIR_OK"));
            const QString proof =
                sync::messages::parse(frame.payload).value(QStringLiteral("proof")).toString();
            check(proof
                      == sync::PairingCrypto::hex(
                          sync::PairingCrypto::pairOkProof(pairedKey, cnonce, snonce)),
                  QStringLiteral("PAIR_OK 证明可校验"));
            check(server.pairedPeerCount() == 1, QStringLiteral("设备表新增 1 台设备"));
            check(QFile::exists(server.peersFilePath()),
                  QStringLiteral("sync_peers.json 已生成"));
        }

        // 3) 重连走 AUTH：不再需要配对码
        {
            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("重连: 建立连接"));
            const QString cnonce = sync::PairingCrypto::randomHex(16);
            check(client.send(sync::msg::kHello,
                              sync::messages::hello(clientDev, clientName, cnonce), nullptr),
                  QStringLiteral("重连: 发送 HELLO"));

            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kHelloAck,
                  QStringLiteral("重连: 收到 HELLO_ACK"));
            const QJsonObject ack = sync::messages::parse(frame.payload);
            const QString snonce = ack.value(QStringLiteral("nonce")).toString();
            check(!ack.value(QStringLiteral("need_pair")).toBool(),
                  QStringLiteral("已配对设备 need_pair=false"));

            check(client.send(sync::msg::kAuth,
                              sync::messages::auth(
                                  clientDev,
                                  sync::PairingCrypto::hex(sync::PairingCrypto::authProof(
                                      pairedKey, cnonce, snonce))),
                              &pairedKey),
                  QStringLiteral("重连: 发送 AUTH"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAuthOk,
                  QStringLiteral("重连: 收到 AUTH_OK"));
            check(sync::messages::parse(frame.payload)
                      .value(QStringLiteral("ok"))
                      .toBool(),
                  QStringLiteral("重连: 鉴权结果 ok"));
        }

        // 4) 未握手直接发传输消息：必须被拒
        {
            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("未配对: 建立连接"));
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(QStringLiteral("t1"),
                                                    QStringLiteral("a.jpg"), 1, 1,
                                                    QStringLiteral("00"), 0, clientDev),
                              nullptr),
                  QStringLiteral("未配对: 直接发送 OFFER"));
            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kError,
                  QStringLiteral("未配对: 被拒绝"));
            check(sync::messages::parse(frame.payload)
                          .value(QStringLiteral("error_code"))
                          .toInt()
                      == sync::error_code::kNotPaired,
                  QStringLiteral("未配对: 错误码 = NOT_PAIRED"));
        }

        // 5) 设备表可重新加载且密钥能解密
        {
            sync::PeerStore store(server.peersFilePath());
            store.load();
            check(store.contains(clientDev), QStringLiteral("设备表可重新加载"));
            check(store.peer(clientDev).key == pairedKey,
                  QStringLiteral("长期密钥已加密持久化并可解密"));
            check(store.peer(clientDev).name == clientName, QStringLiteral("设备名已保存"));
        }

        // 6) 手机 → PC 单文件接收（P0-6）：OFFER / DATA / DONE / RESULT
        {
            Vault vault(syncRoot + QStringLiteral("/recv_vault"));
            QString recvErr;
            check(vault.initialize(&recvErr), QStringLiteral("接收库初始化: ") + recvErr);
            check(vault.setupPassword(QStringLiteral("recv-pwd")), QStringLiteral("接收库解锁"));
            server.setUnlockedProvider([&vault]() { return vault.unlocked(); });
            server.setImportHandler([&vault](const QString &tempPath, const QString &originName,
                                             int type, int *recordId, QString *error) {
                return vault.importIncoming(tempPath, originName, type, recordId, error);
            });

            QByteArray payload;
            payload.resize(200 * 1024);
            for (int i = 0; i < payload.size(); ++i)
                payload[i] = static_cast<char>((i * 31 + 7) % 251);
            const QString sha = QString::fromLatin1(
                QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
            const QString inboxPath = QDir(server.inboxDir()).absolutePath();

            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("传输: 建立连接"));
            const QString cnonce = sync::PairingCrypto::randomHex(16);
            check(client.send(sync::msg::kHello,
                              sync::messages::hello(clientDev, clientName, cnonce), nullptr),
                  QStringLiteral("传输: 发送 HELLO"));
            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kHelloAck,
                  QStringLiteral("传输: 收到 HELLO_ACK"));
            const QString snonce =
                sync::messages::parse(frame.payload).value(QStringLiteral("nonce")).toString();
            check(client.send(sync::msg::kAuth,
                              sync::messages::auth(
                                  clientDev,
                                  sync::PairingCrypto::hex(
                                      sync::PairingCrypto::authProof(pairedKey, cnonce, snonce))),
                              &pairedKey),
                  QStringLiteral("传输: 发送 AUTH"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAuthOk,
                  QStringLiteral("传输: 鉴权通过"));

            // P0-8：接收前必须先在电脑端确认，测试里模拟用户点“接收”
            auto waitPending = [&server](bool expected) {
                QElapsedTimer wait;
                wait.start();
                while (server.incomingOfferPending() != expected && wait.elapsed() < 3000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                return server.incomingOfferPending() == expected;
            };
            const QString incomingDir = QDir(server.inboxDir()).filePath(QStringLiteral(".incoming"));

            // 6.1 正常传输
            const QString tid = QStringLiteral("t-normal");
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(tid, QStringLiteral("手机照片.jpg"), 1,
                                                    payload.size(), sha, 0, clientDev),
                              &pairedKey),
                  QStringLiteral("发送 OFFER"));
            check(waitPending(true), QStringLiteral("OFFER 进入待确认状态"));
            check(server.incomingOfferName() == QStringLiteral("手机照片.jpg"),
                  QStringLiteral("待确认项显示文件名"));
            check(server.incomingOfferSize() == payload.size(),
                  QStringLiteral("待确认项携带文件大小"));
            check(!QFileInfo::exists(QDir(incomingDir).filePath(tid + QStringLiteral(".part"))),
                  QStringLiteral("用户确认前不落临时文件"));
            server.acceptIncoming();
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAccept,
                  QStringLiteral("确认后收到 ACCEPT"));
            check(sync::messages::parse(frame.payload)
                      .value(QStringLiteral("accepted"))
                      .toBool(),
                  QStringLiteral("接收方接受"));

            check(client.send(sync::msg::kData, payload, &pairedKey), QStringLiteral("发送 DATA"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kDataAck,
                  QStringLiteral("收到 DATA_ACK"));
            check(qint64(sync::messages::parse(frame.payload)
                             .value(QStringLiteral("received"))
                             .toDouble())
                      == payload.size(),
                  QStringLiteral("ACK 字节数正确"));

            check(client.send(sync::msg::kDone,
                              sync::messages::done(tid, sha, payload.size()), &pairedKey),
                  QStringLiteral("发送 DONE"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kResult,
                  QStringLiteral("收到 RESULT"));
            check(sync::messages::parse(frame.payload)
                      .value(QStringLiteral("ok"))
                      .toBool(),
                  QStringLiteral("接收方回 ok=true"));

            vault.switchType(vault.typeImage());
            const int rowsAfterImport = vault.files()->rowCount();
            const PrivateFile *row = vault.files()->recordAt(0);
            check(rowsAfterImport == 1,
                  QStringLiteral("接收库出现 1 条记录（实际 %1）").arg(rowsAfterImport));
            check(row && row->originName == QStringLiteral("手机照片.jpg"),
                  QStringLiteral("显示名 = 原始文件名"));
            check(row && QFileInfo::exists(row->filePath()), QStringLiteral("私密文件已落盘"));
            check(row && row->size == payload.size(), QStringLiteral("落盘大小一致"));
            check(row && row->dir == inboxPath, QStringLiteral("落在 inbox/ 目录"));
            check(!QFileInfo::exists(QDir(server.inboxDir()).filePath(tid + QStringLiteral(".part"))),
                  QStringLiteral("完成后不留 .part"));

            // 6.2 内容被篡改：校验失败必须拒绝且不产生记录
            QByteArray bad = payload;
            bad[0] = static_cast<char>(bad.at(0) ^ 0x5A);
            const QString badTid = QStringLiteral("t-bad");
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(badTid, QStringLiteral("坏文件.jpg"), 1,
                                                    bad.size(), sha, 0, clientDev),
                              &pairedKey),
                  QStringLiteral("篡改: 发送 OFFER"));
            check(waitPending(true), QStringLiteral("篡改: OFFER 进入待确认状态"));
            server.acceptIncoming();
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAccept,
                  QStringLiteral("篡改: 收到 ACCEPT"));
            check(client.send(sync::msg::kData, bad, &pairedKey), QStringLiteral("篡改: 发送 DATA"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kDataAck,
                  QStringLiteral("篡改: 收到 DATA_ACK"));
            check(client.send(sync::msg::kDone,
                              sync::messages::done(badTid, sha, bad.size()), &pairedKey),
                  QStringLiteral("篡改: 发送 DONE"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kResult,
                  QStringLiteral("篡改: 收到 RESULT"));
            const QJsonObject badResult = sync::messages::parse(frame.payload);
            check(!badResult.value(QStringLiteral("ok")).toBool(),
                  QStringLiteral("篡改: ok=false"));
            check(badResult.value(QStringLiteral("error_code")).toInt()
                      == sync::error_code::kChecksumMismatch,
                  QStringLiteral("篡改: 错误码 = CHECKSUM_MISMATCH"));
            const int rowsAfterTamper = vault.files()->rowCount();
            check(rowsAfterTamper == 1,
                  QStringLiteral("篡改: 不产生新记录（实际 %1）").arg(rowsAfterTamper));
            check(!QFileInfo::exists(
                      QDir(server.inboxDir()).filePath(badTid + QStringLiteral(".part"))),
                  QStringLiteral("篡改: .part 已清理"));

            // 6.3 电脑端未解锁时拒绝接收
            server.setUnlockedProvider([]() { return false; });
            const QString lockedTid = QStringLiteral("t-locked");
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(lockedTid, QStringLiteral("锁定.jpg"), 1,
                                                    payload.size(), sha, 0, clientDev),
                              &pairedKey),
                  QStringLiteral("未解锁: 发送 OFFER"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kError,
                  QStringLiteral("未解锁: 被拒绝"));
            check(sync::messages::parse(frame.payload)
                          .value(QStringLiteral("error_code"))
                          .toInt()
                      == sync::error_code::kLocked,
                  QStringLiteral("未解锁: 错误码 = LOCKED"));
            check(!server.incomingOfferPending(),
                  QStringLiteral("未解锁: 不进入待确认状态"));
            server.setUnlockedProvider([&vault]() { return vault.unlocked(); });

            // 6.4 电脑端用户点“拒绝”：手机收到 ACCEPT accepted=false，且不建临时文件
            const QString rejectTid = QStringLiteral("t-reject");
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(rejectTid, QStringLiteral("拒绝.jpg"), 1,
                                                    payload.size(), sha, 0, clientDev),
                              &pairedKey),
                  QStringLiteral("拒绝: 发送 OFFER"));
            check(waitPending(true), QStringLiteral("拒绝: OFFER 进入待确认状态"));
            server.rejectIncoming();
            check(!server.incomingOfferPending(), QStringLiteral("拒绝: 待确认状态已清除"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAccept,
                  QStringLiteral("拒绝: 收到 ACCEPT"));
            check(!sync::messages::parse(frame.payload)
                       .value(QStringLiteral("accepted"))
                       .toBool(),
                  QStringLiteral("拒绝: accepted=false"));
            check(!QFileInfo::exists(
                      QDir(incomingDir).filePath(rejectTid + QStringLiteral(".part"))),
                  QStringLiteral("拒绝: 不落临时文件"));

            // 6.5 空文件 / 超大文件：OFFER 阶段直接拒绝，不进入待确认
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(QStringLiteral("t-empty"),
                                                    QStringLiteral("空文件.txt"), 3, 0, sha, 0,
                                                    clientDev),
                              &pairedKey),
                  QStringLiteral("空文件: 发送 OFFER"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kError,
                  QStringLiteral("空文件: 被拒绝"));
            check(sync::messages::parse(frame.payload)
                          .value(QStringLiteral("error_code"))
                          .toInt()
                      == sync::error_code::kFileTooLarge,
                  QStringLiteral("空文件: 错误码 = FILE_TOO_LARGE"));
            check(!server.incomingOfferPending(),
                  QStringLiteral("空文件: 不进入待确认状态"));

            const qint64 hugeSize = sync::kMaxFileSize + 1;
            check(client.send(sync::msg::kOffer,
                              sync::messages::offer(QStringLiteral("t-huge"),
                                                    QStringLiteral("超大.mp4"), 2, hugeSize, sha,
                                                    0, clientDev),
                              &pairedKey),
                  QStringLiteral("超大: 发送 OFFER"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kError,
                  QStringLiteral("超大: 被拒绝"));
            check(sync::messages::parse(frame.payload)
                          .value(QStringLiteral("error_code"))
                          .toInt()
                      == sync::error_code::kFileTooLarge,
                  QStringLiteral("超大: 错误码 = FILE_TOO_LARGE"));
            check(!server.incomingOfferPending(),
                  QStringLiteral("超大: 不进入待确认状态"));
        }

        // 7) PC → 手机 单文件发送（P0-7）：OFFER / ACCEPT / DATA / ACK / DONE / RESULT
        {
            // 上一段的 Vault 已析构，这里换掉捕获，避免悬空引用
            server.setImportHandler(nullptr);
            server.setUnlockedProvider([]() { return true; });

            const QString sendPath = syncRoot + QStringLiteral("/send_src.bin");
            // 超过一块（4MB），用来验证分块与最多 4 块未 ACK 的节奏
            QByteArray content(int(sync::kChunkSize + 200 * 1024), '\0');
            for (int i = 0; i < content.size(); ++i)
                content[i] = static_cast<char>((i * 17 + 3) % 253);
            {
                QFile file(sendPath);
                check(file.open(QIODevice::WriteOnly), QStringLiteral("发送: 准备源文件"));
                file.write(content);
            }
            const QString contentSha = QString::fromLatin1(
                QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());

            TestPeerClient client;
            check(client.connectTo(port), QStringLiteral("发送: 建立连接"));
            const QString cnonce = sync::PairingCrypto::randomHex(16);
            check(client.send(sync::msg::kHello,
                              sync::messages::hello(clientDev, clientName, cnonce), nullptr),
                  QStringLiteral("发送: 发送 HELLO"));
            sync::Frame frame;
            check(client.waitFrame(nullptr, &frame) && frame.type == sync::msg::kHelloAck,
                  QStringLiteral("发送: 收到 HELLO_ACK"));
            const QString snonce =
                sync::messages::parse(frame.payload).value(QStringLiteral("nonce")).toString();
            check(client.send(sync::msg::kAuth,
                              sync::messages::auth(
                                  clientDev,
                                  sync::PairingCrypto::hex(
                                      sync::PairingCrypto::authProof(pairedKey, cnonce, snonce))),
                              &pairedKey),
                  QStringLiteral("发送: 发送 AUTH"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kAuthOk,
                  QStringLiteral("发送: 鉴权通过"));
            check(server.peerConnected(), QStringLiteral("发送: 服务端认为手机在线"));

            bool sendDone = false;
            bool sendOk = false;
            QString sendMessage;
            const QMetaObject::Connection watch = QObject::connect(
                &server, &sync::DeviceSyncServer::sendFinished,
                [&](bool ok, const QString &message) {
                    sendDone = true;
                    sendOk = ok;
                    sendMessage = message;
                });

            // 7.1 正常发送
            check(server.sendFile(sendPath, QStringLiteral("电脑视频.mp4"), 2),
                  QStringLiteral("发送: 发起请求"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kOffer,
                  QStringLiteral("发送: 手机收到 OFFER"));
            const QJsonObject offerObj = sync::messages::parse(frame.payload);
            const QString tid = offerObj.value(QStringLiteral("tid")).toString();
            check(offerObj.value(QStringLiteral("sha256")).toString() == contentSha,
                  QStringLiteral("发送: OFFER 带整文件 sha256"));
            check(qint64(offerObj.value(QStringLiteral("size")).toDouble()) == content.size(),
                  QStringLiteral("发送: OFFER 大小正确"));
            check(offerObj.value(QStringLiteral("type")).toInt() == 2,
                  QStringLiteral("发送: OFFER 类型正确"));

            check(client.send(sync::msg::kAccept,
                              sync::messages::accept(tid, true, QString()), &pairedKey),
                  QStringLiteral("发送: 回 ACCEPT"));

            QByteArray received;
            QCryptographicHash receivedHash(QCryptographicHash::Sha256);
            int dataFrames = 0;
            bool gotDone = false;
            bool ackFailed = false;
            while (true) {
                if (!client.waitFrame(&pairedKey, &frame, 8000))
                    break;
                if (frame.type == sync::msg::kData) {
                    received.append(frame.payload);
                    receivedHash.addData(frame.payload);
                    ++dataFrames;
                    if (!client.send(sync::msg::kDataAck,
                                     sync::messages::dataAck(received.size()), &pairedKey)) {
                        ackFailed = true;
                        break;
                    }
                } else if (frame.type == sync::msg::kDone) {
                    gotDone = true;
                    break;
                } else if (frame.type == sync::msg::kCancel || frame.type == sync::msg::kError) {
                    break;
                }
            }
            check(!ackFailed, QStringLiteral("发送: DATA_ACK 全部发出"));
            check(gotDone, QStringLiteral("发送: 收到 DONE"));
            check(dataFrames > 1, QStringLiteral("发送: 大文件被切成多块（%1 块）").arg(dataFrames));
            check(received == content, QStringLiteral("发送: 收到的字节与源文件一致"));
            check(QString::fromLatin1(receivedHash.result().toHex()) == contentSha,
                  QStringLiteral("发送: 收到的内容校验一致"));

            check(client.send(sync::msg::kResult,
                              sync::messages::result(tid, true, 0,
                                                     QStringLiteral("已保存到私密相册")),
                              &pairedKey),
                  QStringLiteral("发送: 回 RESULT"));
            {
                QElapsedTimer wait;
                wait.start();
                while (!sendDone && wait.elapsed() < 3000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            check(sendDone && sendOk, QStringLiteral("发送: 服务端回调成功"));

            // 7.2 手机拒绝接收：必须失败收尾且不留状态
            sendDone = false;
            sendOk = true;
            sendMessage.clear();
            check(server.sendFile(sendPath, QStringLiteral("拒绝.jpg"), 1),
                  QStringLiteral("拒绝: 发起请求"));
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kOffer,
                  QStringLiteral("拒绝: 收到 OFFER"));
            const QString rejectedTid =
                sync::messages::parse(frame.payload).value(QStringLiteral("tid")).toString();
            check(client.send(sync::msg::kAccept,
                              sync::messages::accept(rejectedTid, false,
                                                     QStringLiteral("用户拒绝")),
                              &pairedKey),
                  QStringLiteral("拒绝: 回 ACCEPT accepted=false"));
            {
                QElapsedTimer wait;
                wait.start();
                while (!sendDone && wait.elapsed() < 3000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            check(sendDone && !sendOk, QStringLiteral("拒绝: 服务端回调失败"));
            check(sendMessage.contains(QStringLiteral("拒绝")),
                  QStringLiteral("拒绝: 失败原因为手机拒绝"));
            // 失败时服务端会补一个 CANCEL，把对端残留清掉
            check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kCancel,
                  QStringLiteral("拒绝: 收到 CANCEL"));
            check(server.peerConnected(), QStringLiteral("拒绝: 连接仍保持可用"));

            // 7.3 手机端写入慢（大漫画解压）：DONE 之后长时间没有 RESULT 也不能判"传输超时"。
            //     旧实现把"等数据 ACK"和"等 RESULT"共用 60 秒，稍大的漫画必然误报失败。
            sendDone = false;
            sendOk = false;
            sendMessage.clear();
            {
                check(server.sendFile(sendPath, QStringLiteral("大漫画.zip"), 4),
                      QStringLiteral("慢写入: 发起请求"));
                check(client.waitFrame(&pairedKey, &frame) && frame.type == sync::msg::kOffer,
                      QStringLiteral("慢写入: 手机收到 OFFER"));
                const QString slowTid =
                    sync::messages::parse(frame.payload).value(QStringLiteral("tid")).toString();
                check(client.send(sync::msg::kAccept,
                                  sync::messages::accept(slowTid, true, QString()), &pairedKey),
                      QStringLiteral("慢写入: 回 ACCEPT"));

                QByteArray slowReceived;
                while (!sendDone) {
                    if (!client.waitFrame(&pairedKey, &frame, 8000))
                        break;
                    if (frame.type == sync::msg::kData) {
                        slowReceived.append(frame.payload);
                        client.send(sync::msg::kDataAck,
                                    sync::messages::dataAck(slowReceived.size()), &pairedKey);
                    } else if (frame.type == sync::msg::kDone
                               || frame.type == sync::msg::kCancel
                               || frame.type == sync::msg::kError) {
                        break;
                    }
                }
                check(slowReceived.size() == content.size(),
                      QStringLiteral("慢写入: 数据已收齐（%1 字节）").arg(slowReceived.size()));

                // 故意一声不吭 65 秒：旧代码会在第 60 秒报"传输超时，请检查网络"
                QElapsedTimer quiet;
                quiet.start();
                while (quiet.elapsed() < 65000 && !sendDone)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                check(!sendDone,
                      QStringLiteral("慢写入: 65 秒静默内没有误判超时（已等 %1 ms）")
                          .arg(quiet.elapsed()));

                // 静默期 PC 侧应定期补 HEARTBEAT：手机端 socket 有 60 秒读超时，
                // 没有这些帧它会自己把连接断掉，PC 侧就只能报"手机连接已断开"
                int beats = 0;
                for (int i = 0; i < 30; ++i) {
                    if (!client.waitFrame(&pairedKey, &frame, 120))
                        break;
                    if (frame.type == sync::msg::kHeartbeat)
                        ++beats;
                }
                check(beats >= 2, QStringLiteral("慢写入: 静默期收到保活帧 %1 个").arg(beats));

                if (!sendDone) {
                    // 再补一次"手机落盘心跳"，验证 WaitingResult 阶段收 DATA_ACK 不会出错
                    check(client.send(sync::msg::kDataAck,
                                      sync::messages::dataAck(slowReceived.size()), &pairedKey),
                          QStringLiteral("慢写入: 发落盘心跳"));
                    QElapsedTimer beatWait;
                    beatWait.start();
                    while (beatWait.elapsed() < 1000 && !sendDone)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    check(!sendDone, QStringLiteral("慢写入: 心跳不会打断等待"));

                    check(client.send(sync::msg::kResult,
                                      sync::messages::result(slowTid, true, 0,
                                                             QStringLiteral("漫画已同步")),
                                      &pairedKey),
                          QStringLiteral("慢写入: 回 RESULT"));
                    QElapsedTimer finalWait;
                    finalWait.start();
                    while (!sendDone && finalWait.elapsed() < 3000)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                }
                check(sendDone && sendOk, QStringLiteral("慢写入: 服务端最终回调成功"));
                check(server.peerConnected(), QStringLiteral("慢写入: 连接仍保持可用"));
            }

            // 7.4 PC 多选批量发送：sendFiles 一次入队多个，串行一个一个发
            {
                auto writeSmall = [](const QString &path, const QByteArray &data) {
                    QFile file(path);
                    if (!file.open(QIODevice::WriteOnly))
                        return false;
                    file.write(data);
                    return true;
                };
                const QString batchA = syncRoot + QStringLiteral("/batch_a.bin");
                const QString batchB = syncRoot + QStringLiteral("/batch_b.bin");
                check(writeSmall(batchA, QByteArray(300 * 1024, 'A'))
                          && writeSmall(batchB, QByteArray(120 * 1024, 'B')),
                      QStringLiteral("批量: 准备两个源文件"));

                int finishedCount = 0;
                bool batchAllOk = true;
                const QMetaObject::Connection batchWatch = QObject::connect(
                    &server, &sync::DeviceSyncServer::sendFinished,
                    [&](bool ok, const QString &) {
                        ++finishedCount;
                        if (!ok)
                            batchAllOk = false;
                    });

                QVariantList items;
                {
                    QVariantMap map;
                    map.insert(QStringLiteral("path"), batchA);
                    map.insert(QStringLiteral("name"), QStringLiteral("批量A.jpg"));
                    map.insert(QStringLiteral("type"), 1);
                    items << map;
                    map.insert(QStringLiteral("path"), batchB);
                    map.insert(QStringLiteral("name"), QStringLiteral("批量B.mp4"));
                    map.insert(QStringLiteral("type"), 2);
                    items << map;
                }
                check(server.sendFiles(items) == 2, QStringLiteral("批量: 入队 2 个文件"));
                check(server.batchSending(), QStringLiteral("批量: 进入批量状态"));

                for (int i = 0; i < 2; ++i) {
                    sync::Frame offerFrame;
                    bool gotOffer = false;
                    int waited = 0;
                    while (waited < 4000) {
                        if (client.waitFrame(&pairedKey, &offerFrame, 500)) {
                            if (offerFrame.type == sync::msg::kOffer) {
                                gotOffer = true;
                                break;
                            }
                            continue;   // 保活/心跳帧，跳过
                        }
                        waited += 500;
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    }
                    check(gotOffer, QStringLiteral("批量: 第 %1 个收到 OFFER").arg(i + 1));
                    const QJsonObject batchOffer = sync::messages::parse(offerFrame.payload);
                    const QString expectName =
                        i == 0 ? QStringLiteral("批量A.jpg") : QStringLiteral("批量B.mp4");
                    const int expectType = i == 0 ? 1 : 2;
                    check(batchOffer.value(QStringLiteral("origin_name")).toString() == expectName,
                          QStringLiteral("批量: 第 %1 个是 %2").arg(i + 1).arg(expectName));
                    check(batchOffer.value(QStringLiteral("type")).toInt() == expectType,
                          QStringLiteral("批量: 第 %1 个类型正确").arg(i + 1));
                    check(batchOffer.value(QStringLiteral("remain")).toInt() == (i == 0 ? 1 : 0),
                          QStringLiteral("批量: 第 %1 个带剩余数量").arg(i + 1));
                    const QString batchTid = batchOffer.value(QStringLiteral("tid")).toString();
                    check(client.send(sync::msg::kAccept,
                                      sync::messages::accept(batchTid, true, QString()),
                                      &pairedKey),
                          QStringLiteral("批量: 第 %1 个回 ACCEPT").arg(i + 1));

                    QByteArray batchReceived;
                    bool batchDone = false;
                    while (true) {
                        if (!client.waitFrame(&pairedKey, &frame, 8000))
                            break;
                        if (frame.type == sync::msg::kData) {
                            batchReceived.append(frame.payload);
                            client.send(sync::msg::kDataAck,
                                        sync::messages::dataAck(batchReceived.size()), &pairedKey);
                        } else if (frame.type == sync::msg::kDone) {
                            batchDone = true;
                            break;
                        } else if (frame.type == sync::msg::kCancel
                                   || frame.type == sync::msg::kError) {
                            break;
                        }
                    }
                    check(batchDone, QStringLiteral("批量: 第 %1 个收到 DONE").arg(i + 1));
                    check(client.send(sync::msg::kResult,
                                      sync::messages::result(batchTid, true, 0,
                                                             QStringLiteral("已保存")),
                                      &pairedKey),
                          QStringLiteral("批量: 第 %1 个回 RESULT").arg(i + 1));

                    QElapsedTimer batchWait;
                    batchWait.start();
                    while (finishedCount < i + 1 && batchWait.elapsed() < 3000)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    check(finishedCount == i + 1,
                          QStringLiteral("批量: 第 %1 个已收尾").arg(i + 1));
                }

                check(batchAllOk, QStringLiteral("批量: 两个文件都发送成功"));
                check(!server.batchSending(), QStringLiteral("批量: 队列已清空"));
                check(server.peerConnected(), QStringLiteral("批量: 连接仍保持可用"));
                QObject::disconnect(batchWatch);
            }

            QObject::disconnect(watch);
        }

        // 8) P0-8：UDP 自动发现——模拟手机发探测，PC 应单播回自身信息
        {
            sync::DeviceDiscovery discovery(server.selfDevId(), QStringLiteral("测试电脑"),
                                            server.port());
            check(discovery.start(0), QStringLiteral("发现: 绑定 UDP 端口"));
            const quint16 udpPort = discovery.udpPort();
            check(udpPort != 0, QStringLiteral("发现: 取到 UDP 端口 %1").arg(udpPort));

            QUdpSocket probe;
            check(probe.bind(QHostAddress::LocalHost, 0), QStringLiteral("发现: 探测端绑定"));
            QJsonObject request;
            request.insert(QStringLiteral("svc"), QStringLiteral("album-sync"));
            request.insert(QStringLiteral("dev_id"), QStringLiteral("phone-probe"));
            probe.writeDatagram(QJsonDocument(request).toJson(QJsonDocument::Compact),
                                QHostAddress::LocalHost, udpPort);

            QByteArray reply;
            QElapsedTimer wait;
            wait.start();
            while (reply.isEmpty() && wait.elapsed() < 3000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                if (probe.hasPendingDatagrams()) {
                    const QNetworkDatagram datagram = probe.receiveDatagram();
                    reply = datagram.data();
                }
            }

            const QJsonObject answer = QJsonDocument::fromJson(reply).object();
            check(!reply.isEmpty(), QStringLiteral("发现: 收到探测回包"));
            check(answer.value(QStringLiteral("svc")).toString() == QStringLiteral("album-sync"),
                  QStringLiteral("发现: 回包 svc 正确"));
            check(answer.value(QStringLiteral("dev_id")).toString() == server.selfDevId(),
                  QStringLiteral("发现: 回包携带本机 dev_id"));
            check(answer.value(QStringLiteral("port")).toInt() == int(server.port()),
                  QStringLiteral("发现: 回包携带 TCP 端口"));
            check(answer.value(QStringLiteral("proto_ver")).toInt() == int(sync::kVersion),
                  QStringLiteral("发现: 回包携带协议版本"));
        }

        // 9) P0-9：启动时清理上次异常退出残留的 .part
        {
            const QString staleRoot = syncRoot + QStringLiteral("/stale_root");
            QDir().mkpath(staleRoot + QStringLiteral("/inbox/.incoming"));
            const QString stalePath =
                staleRoot + QStringLiteral("/inbox/.incoming/old.part");
            {
                QFile stale(stalePath);
                check(stale.open(QIODevice::WriteOnly), QStringLiteral("残留: 造一个旧 .part"));
                stale.write("partial");
            }

            sync::DeviceSyncServer staleServer(staleRoot);
            check(staleServer.start(0), QStringLiteral("残留: 服务端启动"));
            check(!QFileInfo::exists(stalePath), QStringLiteral("残留: 启动时已删除 .part"));
            staleServer.stop();
        }
        // 10) P0-10：漫画按章节打包——只带选中章节，且标记为“合并导入”
        {
            const QString comicRoot = workDir + QStringLiteral("/comic_src");
            QDir().mkpath(comicRoot + QStringLiteral("/comicA/c1"));
            QDir().mkpath(comicRoot + QStringLiteral("/comicA/c2"));

            auto writeBytes = [](const QString &path, const QByteArray &data) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(data);
                return true;
            };

            QJsonObject entry;
            entry.insert(QStringLiteral("title"), QStringLiteral("测试漫画"));
            entry.insert(QStringLiteral("dir"), QStringLiteral("comicA"));
            entry.insert(QStringLiteral("cover"), QStringLiteral("cover.image.private"));
            entry.insert(QStringLiteral("chapters"), QStringLiteral("chA.chapterindex.private"));
            QJsonArray comicsJson;
            comicsJson.append(entry);
            QJsonObject rootJson;
            rootJson.insert(QStringLiteral("version"), 1);
            rootJson.insert(QStringLiteral("comics"), comicsJson);
            check(writeBytes(comicRoot + QStringLiteral("/root.comicindex.private"),
                             QJsonDocument(rootJson).toJson(QJsonDocument::Compact)),
                  QStringLiteral("章节打包: 写总索引"));

            QJsonArray chaptersJson;
            for (int i = 1; i <= 2; ++i) {
                QJsonObject chapter;
                chapter.insert(QStringLiteral("number"), i);
                chapter.insert(QStringLiteral("name"), QStringLiteral("第%1章").arg(i));
                chapter.insert(QStringLiteral("label"), QString());
                chapter.insert(QStringLiteral("dir"), QStringLiteral("c%1").arg(i));
                QJsonArray pages;
                pages.append(QStringLiteral("p%1.image.private").arg(i));
                chapter.insert(QStringLiteral("pages"), pages);
                chaptersJson.append(chapter);
            }
            QJsonObject chapterJson;
            chapterJson.insert(QStringLiteral("version"), 1);
            chapterJson.insert(QStringLiteral("chapters"), chaptersJson);
            check(writeBytes(comicRoot + QStringLiteral("/comicA/chA.chapterindex.private"),
                             QJsonDocument(chapterJson).toJson(QJsonDocument::Compact)),
                  QStringLiteral("章节打包: 写章节索引"));
            writeBytes(comicRoot + QStringLiteral("/comicA/cover.image.private"), "cover");
            writeBytes(comicRoot + QStringLiteral("/comicA/c1/p1.image.private"), "page1");
            writeBytes(comicRoot + QStringLiteral("/comicA/c2/p2.image.private"), "page2");

            album::ComicLibrary packLib(workDir + QStringLiteral("/comic_data"));
            packLib.setRootPath(comicRoot);
            packLib.refresh();
            check(packLib.comics().size() == 1, QStringLiteral("章节打包: 读到 1 部漫画"));
            packLib.openComic(0);
            check(packLib.chapters().size() == 2, QStringLiteral("章节打包: 读到 2 章"));

            QString zipPath;
            QString sawMode;
            QObject::connect(&packLib, &album::ComicLibrary::packageReady,
                             [&zipPath, &sawMode](const QString &zip, const QString &name,
                                                   const QString &mode, int remaining) {
                                 Q_UNUSED(name)
                                 Q_UNUSED(remaining)
                                 zipPath = zip;
                                 sawMode = mode;
                             });

            QVariantList selection;
            selection << 0;   // 只发第一章节
            packLib.syncChapters(selection);
            check(packLib.packaging(), QStringLiteral("章节打包: 开始后进入打包状态"));
            check(packLib.packageProgress() >= 0 && packLib.packageProgress() <= 100,
                  QStringLiteral("章节打包: 初始进度在 0-100"));
            QElapsedTimer packTimer;
            packTimer.start();
            while (zipPath.isEmpty() && packTimer.elapsed() < 8000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            check(!zipPath.isEmpty(), QStringLiteral("章节打包: 生成 zip"));
            check(sawMode == QStringLiteral("merge"),
                  QStringLiteral("章节打包: packageReady 带 merge 标记"));
            check(packLib.packageProgress() == 100,
                  QStringLiteral("章节打包: 进度到 100"));
            check(!packLib.packaging(),
                  QStringLiteral("章节打包: 完成后关闭打包状态"));

            if (!zipPath.isEmpty()) {
                QZipReader reader(zipPath);
                QStringList names;
                for (const QZipReader::FileInfo &info : reader.fileInfoList())
                    names << info.filePath;
                check(names.contains(QStringLiteral("root.comicindex.private")),
                      QStringLiteral("章节打包: 包内有总索引"));
                check(names.contains(QStringLiteral("comicA/chA.chapterindex.private")),
                      QStringLiteral("章节打包: 包内有章节索引"));
                check(names.contains(QStringLiteral("comicA/c1/p1.image.private")),
                      QStringLiteral("章节打包: 包内有选中章节的页"));
                check(!names.contains(QStringLiteral("comicA/c2/p2.image.private")),
                      QStringLiteral("章节打包: 未选中的章节没被打进去"));

                const QJsonArray packedChapters =
                    QJsonDocument::fromJson(
                        reader.fileData(QStringLiteral("comicA/chA.chapterindex.private")))
                        .object()
                        .value(QStringLiteral("chapters"))
                        .toArray();
                check(packedChapters.size() == 1,
                      QStringLiteral("章节打包: 章节索引只保留 1 章"));
                const QJsonArray packedComics =
                    QJsonDocument::fromJson(reader.fileData(QStringLiteral("root.comicindex.private")))
                        .object()
                        .value(QStringLiteral("comics"))
                        .toArray();
                check(packedComics.size() == 1,
                      QStringLiteral("章节打包: 总索引只保留当前这部漫画"));
                reader.close();
            }

            // 收尾：结束同步状态并删掉打包产物
            packLib.finishSync(true, QStringLiteral("测试完成"));
            if (!zipPath.isEmpty())
                QFile::remove(zipPath);
        }

        // 10b) 单部漫画同步：多部库里只打包目标那一部，并标记为“整部覆盖”
        {
            const QString comicRoot = workDir + QStringLiteral("/comic_single");
            QDir().mkpath(comicRoot + QStringLiteral("/comicS/c1"));
            QDir().mkpath(comicRoot + QStringLiteral("/comicT/c9"));

            auto writeBytes = [](const QString &path, const QByteArray &data) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(data);
                return true;
            };
            auto writeJson = [](const QString &path, const QJsonObject &obj) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
                return true;
            };

            // 两部漫画：目标 comicS（2 页）和应该被忽略的 comicT（1 页）
            QJsonArray comicsJson;
            for (auto pair : { qMakePair(QStringLiteral("comicS"), QStringLiteral("目标漫画")),
                               qMakePair(QStringLiteral("comicT"), QStringLiteral("其他漫画")) }) {
                QJsonObject entry;
                entry.insert(QStringLiteral("title"), pair.second);
                entry.insert(QStringLiteral("dir"), pair.first);
                entry.insert(QStringLiteral("chapters"), pair.first + QStringLiteral(".ch"));
                comicsJson.append(entry);
            }
            QJsonObject rootJson;
            rootJson.insert(QStringLiteral("version"), 1);
            rootJson.insert(QStringLiteral("comics"), comicsJson);
            check(writeJson(comicRoot + QStringLiteral("/root.comicindex.private"), rootJson),
                  QStringLiteral("单部同步: 写总索引（2 部）"));

            QJsonArray sChapters;
            {
                QJsonObject chapter;
                chapter.insert(QStringLiteral("number"), 1);
                chapter.insert(QStringLiteral("dir"), QStringLiteral("c1"));
                QJsonArray pages;
                pages.append(QStringLiteral("p1.image.private"));
                pages.append(QStringLiteral("p2.image.private"));
                chapter.insert(QStringLiteral("pages"), pages);
                sChapters.append(chapter);
                writeBytes(comicRoot + QStringLiteral("/comicS/c1/p1.image.private"), "pageS");
                writeBytes(comicRoot + QStringLiteral("/comicS/c1/p2.image.private"), "pageS");
            }
            QJsonObject sDoc;
            sDoc.insert(QStringLiteral("version"), 1);
            sDoc.insert(QStringLiteral("chapters"), sChapters);
            check(writeJson(comicRoot + QStringLiteral("/comicS/comicS.ch"), sDoc),
                  QStringLiteral("单部同步: 写目标漫画章节索引"));

            QJsonObject tChapter;
            tChapter.insert(QStringLiteral("number"), 1);
            tChapter.insert(QStringLiteral("dir"), QStringLiteral("c9"));
            QJsonArray tPages;
            tPages.append(QStringLiteral("p9.image.private"));
            tChapter.insert(QStringLiteral("pages"), tPages);
            QJsonArray tChapters;
            tChapters.append(tChapter);
            QJsonObject tDoc;
            tDoc.insert(QStringLiteral("version"), 1);
            tDoc.insert(QStringLiteral("chapters"), tChapters);
            writeJson(comicRoot + QStringLiteral("/comicT/comicT.ch"), tDoc);
            writeBytes(comicRoot + QStringLiteral("/comicT/c9/p9.image.private"), "pageT");

            album::ComicLibrary singleLib(workDir + QStringLiteral("/comic_single_data"));
            singleLib.setRootPath(comicRoot);
            singleLib.refresh();
            check(singleLib.comics().size() == 2, QStringLiteral("单部同步: 读到 2 部"));

            QString zipPath;
            QString sawMode;
            QObject::connect(&singleLib, &album::ComicLibrary::packageReady,
                             [&zipPath, &sawMode](const QString &zip, const QString &name,
                                                   const QString &mode, int remaining) {
                                 Q_UNUSED(name)
                                 Q_UNUSED(remaining)
                                 zipPath = zip;
                                 sawMode = mode;
                             });

            singleLib.syncComic(0);
            QElapsedTimer timer;
            timer.start();
            while (zipPath.isEmpty() && timer.elapsed() < 8000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            check(!zipPath.isEmpty(), QStringLiteral("单部同步: 生成 zip"));
            check(sawMode == QStringLiteral("replace"),
                  QStringLiteral("单部同步: packageReady 带 replace 标记"));

            if (!zipPath.isEmpty()) {
                QZipReader reader(zipPath);
                QStringList names;
                for (const QZipReader::FileInfo &info : reader.fileInfoList())
                    names << info.filePath;
                check(names.contains(QStringLiteral("comicS/c1/p1.image.private"))
                          && names.contains(QStringLiteral("comicS/c1/p2.image.private")),
                      QStringLiteral("单部同步: 目标漫画的页都在"));
                check(!names.contains(QStringLiteral("comicT/c9/p9.image.private")),
                      QStringLiteral("单部同步: 其他漫画没被打进去"));
                const QJsonArray packedComics =
                    QJsonDocument::fromJson(reader.fileData(QStringLiteral("root.comicindex.private")))
                        .object()
                        .value(QStringLiteral("comics"))
                        .toArray();
                check(packedComics.size() == 1, QStringLiteral("单部同步: 总索引只留 1 部"));
                const QJsonArray packedChapters =
                    QJsonDocument::fromJson(reader.fileData(QStringLiteral("comicS/comicS.ch")))
                        .object()
                        .value(QStringLiteral("chapters"))
                        .toArray();
                check(packedChapters.size() == 1, QStringLiteral("单部同步: 章节索引带上整部"));
                reader.close();
            }

            singleLib.finishSync(true, QStringLiteral("单部同步测试完成"));
            if (!zipPath.isEmpty())
                QFile::remove(zipPath);

            // 10c) 整库同步流水线：A 在发送时，B 已经在后台打好，A 结束后直接发 B
            {
                QStringList batchZips;
                QStringList batchModes;
                QStringList batchDirs;
                QList<int> batchRemaining;
                QMetaObject::Connection batchConn;
                batchConn = QObject::connect(&singleLib, &album::ComicLibrary::packageReady,
                                 [&batchZips, &batchModes, &batchDirs, &batchRemaining](
                                     const QString &zip, const QString &name,
                                     const QString &mode, int remaining) {
                                     Q_UNUSED(name)
                                     batchZips.append(zip);
                                     batchModes.append(mode);
                                     batchRemaining.append(remaining);
                                     QZipReader reader(zip);
                                     const QJsonArray comics =
                                         QJsonDocument::fromJson(
                                             reader.fileData(
                                                 QStringLiteral("root.comicindex.private")))
                                             .object()
                                             .value(QStringLiteral("comics"))
                                             .toArray();
                                     reader.close();
                                     batchDirs.append(
                                         comics.size() == 1
                                             ? comics.first().toObject()
                                                   .value(QStringLiteral("dir"))
                                                   .toString()
                                             : QString());
                                 });
                singleLib.syncToAndroid();
                QElapsedTimer batchTimer;
                batchTimer.start();
                while (batchZips.size() < 1 && batchTimer.elapsed() < 8000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                check(batchZips.size() == 1,
                      QStringLiteral("整库流水线: 先发出第一部"));
                if (batchZips.size() == 1) {
                    // 模拟手机接收完 A，流水线应立刻发出后台已经打好的 B
                    singleLib.finishSync(true, QStringLiteral("模拟第一部发送完成"));
                    QElapsedTimer waitSecond;
                    waitSecond.start();
                    while (batchZips.size() < 2 && waitSecond.elapsed() < 8000)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                }
                check(batchZips.size() == 2,
                      QStringLiteral("整库流水线: A 发完立即发出预打包的 B"));
                if (batchZips.size() >= 2) {
                    const QString firstDir = batchDirs.value(0);
                    const QString secondDir = batchDirs.value(1);
                    check(!firstDir.isEmpty() && !secondDir.isEmpty()
                              && firstDir != secondDir,
                          QStringLiteral("整库流水线: 两包分别是不同的漫画（%1 / %2）")
                              .arg(firstDir, secondDir));
                    check(batchModes.value(0) == QStringLiteral("replace")
                              && batchModes.value(1) == QStringLiteral("replace"),
                          QStringLiteral("整库流水线: 每部都按整部覆盖发送"));
                    check(batchRemaining.value(0) == 1 && batchRemaining.value(1) == 0,
                          QStringLiteral("整库流水线: OFFER 带剩余数量供手机连续接收"));
                }
                singleLib.finishSync(true, QStringLiteral("整库流水线测试完成"));
                for (const QString &zip : batchZips)
                    QFile::remove(zip);
                QObject::disconnect(batchConn);
            }

            // 10d) 批量发送：只发勾选的一部，不通读整库
            {
                QStringList subsetZips;
                QStringList subsetDirs;
                QList<int> subsetRemaining;
                const QMetaObject::Connection subsetConn =
                    QObject::connect(&singleLib, &album::ComicLibrary::packageReady,
                                     [&subsetZips, &subsetDirs, &subsetRemaining](
                                         const QString &zip, const QString &name,
                                         const QString &mode, int remaining) {
                                         Q_UNUSED(name)
                                         Q_UNUSED(mode)
                                         subsetZips.append(zip);
                                         subsetRemaining.append(remaining);
                                         QZipReader reader(zip);
                                         const QJsonArray comics =
                                             QJsonDocument::fromJson(
                                                 reader.fileData(
                                                     QStringLiteral("root.comicindex.private")))
                                                 .object()
                                                 .value(QStringLiteral("comics"))
                                                 .toArray();
                                         reader.close();
                                         subsetDirs.append(
                                             comics.size() == 1
                                                 ? comics.first().toObject()
                                                       .value(QStringLiteral("dir"))
                                                       .toString()
                                                 : QString());
                                     });

                QVariantList subset;
                subset << 1;
                singleLib.syncComics(subset);
                QElapsedTimer subsetTimer;
                subsetTimer.start();
                while (subsetZips.size() < 1 && subsetTimer.elapsed() < 8000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                check(subsetZips.size() == 1,
                      QStringLiteral("批量发送: 只打勾选的一部"));
                check(subsetDirs.value(0) == QStringLiteral("comicT"),
                      QStringLiteral("批量发送: 发送的是勾选的漫画"));
                check(subsetRemaining.value(0) == 0,
                      QStringLiteral("批量发送: 单部批次剩余数量为 0"));
                singleLib.finishSync(true, QStringLiteral("批量发送测试完成"));
                for (const QString &zip : subsetZips)
                    QFile::remove(zip);
                QObject::disconnect(subsetConn);
            }
        }

        // 11) P0-10：OFFER 的合并标记（手机端据此决定“合并导入”还是“整体覆盖”）
        {
            const QByteArray plain = sync::messages::offer(QStringLiteral("t1"),
                                                           QStringLiteral("comic-sync.zip"), 4,
                                                           1024,
                                                           QString(64, QLatin1Char('a')),
                                                           0, QStringLiteral("pc"));
            const QJsonObject plainObj = QJsonDocument::fromJson(plain).object();
            check(plainObj.value(QStringLiteral("mode")).toString().isEmpty(),
                  QStringLiteral("合并标记: 普通发送不带 mode"));

            const QByteArray merged = sync::messages::offer(QStringLiteral("t2"),
                                                            QStringLiteral("comic-sync.zip"), 4,
                                                            1024,
                                                            QString(64, QLatin1Char('a')),
                                                            0, QStringLiteral("pc"),
                                                            QStringLiteral("merge"));
            check(QJsonDocument::fromJson(merged).object().value(QStringLiteral("mode")).toString()
                      == QStringLiteral("merge"),
                  QStringLiteral("合并标记: 章节发送带 mode=merge"));

            const QByteArray replaced = sync::messages::offer(QStringLiteral("t3"),
                                                             QStringLiteral("comic-sync.zip"), 4,
                                                             1024,
                                                             QString(64, QLatin1Char('a')),
                                                             0, QStringLiteral("pc"),
                                                             QStringLiteral("replace"));
            check(QJsonDocument::fromJson(replaced).object().value(QStringLiteral("mode")).toString()
                      == QStringLiteral("replace"),
                  QStringLiteral("合并标记: 整部同步带 mode=replace"));
        }

        // 12) 整部漫画隐藏：默认不进网格，打开“显示隐藏漫画”后带 hidden 标记显示
        {
            const QString comicRoot = workDir + QStringLiteral("/comic_hide");
            QDir().mkpath(comicRoot + QStringLiteral("/comicH/c1"));

            QJsonObject entry;
            entry.insert(QStringLiteral("title"), QStringLiteral("隐藏测试漫画"));
            entry.insert(QStringLiteral("dir"), QStringLiteral("comicH"));
            entry.insert(QStringLiteral("chapters"), QStringLiteral("chH.chapterindex.private"));
            QJsonArray comicsJson;
            comicsJson.append(entry);
            QJsonObject rootJson;
            rootJson.insert(QStringLiteral("version"), 1);
            rootJson.insert(QStringLiteral("comics"), comicsJson);

            auto writeJsonFile = [](const QString &path, const QJsonObject &obj) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
                return true;
            };

            check(writeJsonFile(comicRoot + QStringLiteral("/root.comicindex.private"), rootJson),
                  QStringLiteral("漫画隐藏: 写总索引"));

            QJsonObject chapter;
            chapter.insert(QStringLiteral("number"), 1);
            chapter.insert(QStringLiteral("label"), QStringLiteral("第1章"));
            chapter.insert(QStringLiteral("dir"), QStringLiteral("c1"));
            QJsonArray pages;
            pages.append(QStringLiteral("p1.image.private"));
            chapter.insert(QStringLiteral("pages"), pages);
            QJsonArray chaptersJson;
            chaptersJson.append(chapter);
            QJsonObject chapterRoot;
            chapterRoot.insert(QStringLiteral("version"), 1);
            chapterRoot.insert(QStringLiteral("chapters"), chaptersJson);
            check(writeJsonFile(
                      comicRoot + QStringLiteral("/comicH/chH.chapterindex.private"), chapterRoot),
                  QStringLiteral("漫画隐藏: 写章节索引"));
            {
                QFile page(comicRoot + QStringLiteral("/comicH/c1/p1.image.private"));
                if (page.open(QIODevice::WriteOnly))
                    page.write("page1");
            }

            album::ComicLibrary hideLib(workDir + QStringLiteral("/comic_hide_data"));
            hideLib.setRootPath(comicRoot);
            hideLib.refresh();
            check(hideLib.comics().size() == 1, QStringLiteral("漫画隐藏: 初始能看到 1 部"));

            hideLib.hideComic(0, true);
            check(hideLib.comics().isEmpty(), QStringLiteral("漫画隐藏: 隐藏后网格不再显示"));

            hideLib.setShowHiddenComics(true);
            check(hideLib.comics().size() == 1, QStringLiteral("漫画隐藏: 打开开关后重新显示"));
            check(hideLib.comics().first().toMap().value(QStringLiteral("hidden")).toBool(),
                  QStringLiteral("漫画隐藏: 条目带 hidden 标记"));

            hideLib.setShowHiddenComics(false);
            check(hideLib.comics().isEmpty(), QStringLiteral("漫画隐藏: 关掉开关又隐藏"));

            // 收尾：取消隐藏并恢复开关，避免污染真实设置
            hideLib.hideComic(0, false);
            check(hideLib.comics().size() == 1, QStringLiteral("漫画隐藏: 取消隐藏后立刻恢复显示"));
            check(!hideLib.comics().first().toMap().value(QStringLiteral("hidden")).toBool(),
                  QStringLiteral("漫画隐藏: 取消后 hidden 标记为 false"));
            hideLib.setShowHiddenComics(false);
        }

        // 13) 恢复（解密导出）：把 .image.private 页面还原成普通图片，按章节建目录
        {
            const QString comicRoot = workDir + QStringLiteral("/comic_restore");
            QDir().mkpath(comicRoot + QStringLiteral("/comicR/c1"));

            QJsonObject entry;
            entry.insert(QStringLiteral("title"), QStringLiteral("恢复测试漫画"));
            entry.insert(QStringLiteral("dir"), QStringLiteral("comicR"));
            entry.insert(QStringLiteral("chapters"), QStringLiteral("chR.chapterindex.private"));
            QJsonArray comicsJson;
            comicsJson.append(entry);
            QJsonObject rootJson;
            rootJson.insert(QStringLiteral("version"), 1);
            rootJson.insert(QStringLiteral("comics"), comicsJson);

            auto writeJsonFile = [](const QString &path, const QJsonObject &obj) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
                return true;
            };

            check(writeJsonFile(comicRoot + QStringLiteral("/root.comicindex.private"), rootJson),
                  QStringLiteral("恢复: 写总索引"));

            QJsonObject chapter;
            chapter.insert(QStringLiteral("number"), 1);
            chapter.insert(QStringLiteral("name"), QStringLiteral("在沙滩遇见的她"));
            chapter.insert(QStringLiteral("dir"), QStringLiteral("c1"));
            QJsonArray pages;
            pages.append(QStringLiteral("p1.image.private"));
            pages.append(QStringLiteral("p2.image.private"));
            chapter.insert(QStringLiteral("pages"), pages);
            QJsonArray chaptersJson;
            chaptersJson.append(chapter);
            QJsonObject chapterRoot;
            chapterRoot.insert(QStringLiteral("version"), 1);
            chapterRoot.insert(QStringLiteral("chapters"), chaptersJson);
            check(writeJsonFile(
                      comicRoot + QStringLiteral("/comicR/chR.chapterindex.private"), chapterRoot),
                  QStringLiteral("恢复: 写章节索引"));

            // 两页真实 PNG，验证按内容判断后缀（.private 里其实是 png）
            for (int i = 1; i <= 2; ++i) {
                QImage img(8, 8, QImage::Format_RGB32);
                img.fill(QColor(40 + i * 30, 90, 160));
                img.save(comicRoot + QStringLiteral("/comicR/c1/p%1.image.private").arg(i),
                         "PNG");
            }

            album::ComicLibrary restoreLib(workDir + QStringLiteral("/comic_restore_data"));
            restoreLib.setRootPath(comicRoot);
            restoreLib.refresh();
            check(restoreLib.comics().size() == 1, QStringLiteral("恢复: 能看到 1 部"));
            restoreLib.openComic(0);

            const QString outDir = workDir + QStringLiteral("/导出/漫画");
            restoreLib.setExportPath(outDir);
            QDir().mkpath(outDir);

            bool finished = false;
            bool okFlag = false;
            QEventLoop loop;
            QObject::connect(&restoreLib, &album::ComicLibrary::restoreFinished, &loop,
                             [&](bool ok, const QString &) {
                                 finished = true;
                                 okFlag = ok;
                                 loop.quit();
                             });
            QTimer::singleShot(15000, &loop, &QEventLoop::quit);
            restoreLib.restoreComicToExport(-1);
            loop.exec();

            check(finished && okFlag, QStringLiteral("恢复: 导出完成"));

            const QString titleDir = outDir + QStringLiteral("/恢复测试漫画");
            check(QFileInfo(titleDir).isDir(), QStringLiteral("恢复: 按漫画标题建目录"));
            check(QFileInfo::exists(titleDir + QStringLiteral("/001 在沙滩遇见的她/001.png"))
                      && QFileInfo::exists(titleDir + QStringLiteral("/001 在沙滩遇见的她/002.png")),
                  QStringLiteral("恢复: 页面还原成 .png 且按页码命名"));
            check(!QFileInfo::exists(comicRoot + QStringLiteral("/恢复测试漫画")),
                  QStringLiteral("恢复: 不会写回漫画库"));
            restoreLib.setShowHiddenComics(false);
        }

        // 14) 漫画库导入列表：直接从 comic-library/comic 列出并标记更新
        {
            const QString sourceRoot = workDir + QStringLiteral("/comic_import_source");
            const QString targetRoot = workDir + QStringLiteral("/comic_import_target");
            auto writeJsonFile = [](const QString &path, const QJsonObject &obj) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
                return true;
            };
            auto writeBytes = [](const QString &path, const QByteArray &data) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(data);
                return true;
            };
            // 造一部带章节索引的漫画，返回可直接放进总索引的条目
            auto makeComic = [&](const QString &root, const QString &dirName,
                                 const QString &title, const QVector<int> &chapterPages) {
                QJsonArray chapters;
                const QString comicDir = root + QLatin1Char('/') + dirName;
                QDir().mkpath(comicDir);
                for (int ci = 0; ci < chapterPages.size(); ++ci) {
                    const QString chapterDir = QStringLiteral("c%1").arg(ci + 1);
                    QDir().mkpath(comicDir + QLatin1Char('/') + chapterDir);
                    QJsonArray pages;
                    for (int pi = 0; pi < chapterPages.at(ci); ++pi) {
                        const QString pageName =
                            QStringLiteral("p%1.image.private").arg(pi + 1);
                        writeBytes(comicDir + QLatin1Char('/') + chapterDir
                                   + QLatin1Char('/') + pageName,
                                   QByteArray("page-") + QByteArray::number(ci + 1)
                                       + QByteArray("-") + QByteArray::number(pi + 1));
                        pages.append(pageName);
                    }
                    QJsonObject chapter;
                    chapter.insert(QStringLiteral("number"), ci + 1);
                    chapter.insert(QStringLiteral("name"), QStringLiteral("第%1章").arg(ci + 1));
                    chapter.insert(QStringLiteral("label"), QString());
                    chapter.insert(QStringLiteral("dir"), chapterDir);
                    chapter.insert(QStringLiteral("pages"), pages);
                    chapters.append(chapter);
                }
                QJsonObject chapterDoc;
                chapterDoc.insert(QStringLiteral("version"), 1);
                chapterDoc.insert(QStringLiteral("chapters"), chapters);
                const QString chapterIndex =
                    QStringLiteral("chapters.chapterindex.private");
                writeJsonFile(comicDir + QLatin1Char('/') + chapterIndex, chapterDoc);
                // 封面可选，缺失时导入会自动回退到第一页
                const QString cover = QStringLiteral("cover.image.private");
                writeBytes(comicDir + QLatin1Char('/') + cover, "cover");
                QJsonObject entry;
                entry.insert(QStringLiteral("title"), title);
                entry.insert(QStringLiteral("dir"), dirName);
                entry.insert(QStringLiteral("cover"), cover);
                entry.insert(QStringLiteral("chapters"), chapterIndex);
                return entry;
            };
            auto writeRoot = [&](const QString &root, const QJsonArray &comics) {
                QJsonObject doc;
                doc.insert(QStringLiteral("version"), 1);
                doc.insert(QStringLiteral("comics"), comics);
                return writeJsonFile(root + QStringLiteral("/root.comicindex.private"), doc);
            };

            QDir().mkpath(sourceRoot);
            QDir().mkpath(targetRoot);
            QJsonArray sourceComics;
            sourceComics.append(makeComic(sourceRoot, QStringLiteral("srcA"),
                                          QStringLiteral("测试更新漫画"), {2, 1}));
            sourceComics.append(makeComic(sourceRoot, QStringLiteral("srcB"),
                                          QStringLiteral("测试已导入漫画"), {1, 1}));
            sourceComics.append(makeComic(sourceRoot, QStringLiteral("srcC"),
                                          QStringLiteral("测试新漫画"), {1}));
            check(writeRoot(sourceRoot, sourceComics), QStringLiteral("导入列表: 写来源总索引"));

            QJsonArray targetComics;
            targetComics.append(makeComic(targetRoot, QStringLiteral("tgtA"),
                                          QStringLiteral("测试更新漫画"), {1}));
            targetComics.append(makeComic(targetRoot, QStringLiteral("tgtB"),
                                          QStringLiteral("测试已导入漫画"), {1, 1}));
            check(writeRoot(targetRoot, targetComics), QStringLiteral("导入列表: 写目标总索引"));

            album::ComicLibrary importLib(workDir + QStringLiteral("/comic_import_data"));
            importLib.setRootPath(targetRoot);
            importLib.setImportSourcePath(sourceRoot);
            importLib.refreshImportCandidates();
            check(importLib.importCandidates().size() == 3,
                  QStringLiteral("导入列表: 列出来源 3 部"));
            check(importLib.importSummary().contains(QStringLiteral("未导入 1")),
                  QStringLiteral("导入列表: 汇总有 1 部未导入"));
            check(importLib.importSummary().contains(QStringLiteral("可更新 1")),
                  QStringLiteral("导入列表: 汇总有 1 部可更新"));

            auto candidateIndex = [&](const QString &title) {
                const QVariantList list = importLib.importCandidates();
                for (int i = 0; i < list.size(); ++i) {
                    if (list.at(i).toMap().value(QStringLiteral("title")).toString() == title)
                        return i;
                }
                return -1;
            };
            auto candidateAction = [&](const QString &title) {
                const int index = candidateIndex(title);
                return index < 0 ? QString()
                                 : importLib.importCandidates()
                                       .at(index)
                                       .toMap()
                                       .value(QStringLiteral("actionKind"))
                                       .toString();
            };
            check(candidateAction(QStringLiteral("测试更新漫画")) == QStringLiteral("update"),
                  QStringLiteral("导入列表: 页数变化标为可更新"));
            check(candidateAction(QStringLiteral("测试已导入漫画")) == QStringLiteral("none"),
                  QStringLiteral("导入列表: 章页一致标为已导入"));
            check(candidateAction(QStringLiteral("测试新漫画")) == QStringLiteral("import"),
                  QStringLiteral("导入列表: 新漫画标为可导入"));

            const int newIndex = candidateIndex(QStringLiteral("测试新漫画"));
            bool started = false;
            QEventLoop importLoop;
            QObject::connect(&importLib, &album::ComicLibrary::importingChanged, &importLoop, [&]() {
                if (importLib.importing())
                    started = true;
                else if (started)
                    importLoop.quit();
            });
            QTimer::singleShot(30000, &importLoop, &QEventLoop::quit);
            importLib.importLibraryComic(newIndex);
            check(importLib.importing(), QStringLiteral("导入列表: 导入不阻塞调用线程"));
            importLoop.exec();
            check(!importLib.importing() && importLib.comics().size() == 3,
                  QStringLiteral("导入列表: 新漫画导入完成且有 3 部"));
            check(importLib.importCandidates()
                          .at(candidateIndex(QStringLiteral("测试新漫画")))
                          .toMap()
                          .value(QStringLiteral("statusText"))
                          .toString()
                      == QStringLiteral("已导入"),
                  QStringLiteral("导入列表: 新漫画导入后状态变已导入"));

            const int updateIndex = candidateIndex(QStringLiteral("测试更新漫画"));
            started = false;
            QEventLoop updateLoop;
            QObject::connect(&importLib, &album::ComicLibrary::importingChanged, &updateLoop, [&]() {
                if (importLib.importing())
                    started = true;
                else if (started)
                    updateLoop.quit();
            });
            QTimer::singleShot(30000, &updateLoop, &QEventLoop::quit);
            importLib.importLibraryComic(updateIndex);
            check(importLib.importing(), QStringLiteral("导入列表: 更新不阻塞调用线程"));
            updateLoop.exec();
            check(importLib.comics().size() == 3,
                  QStringLiteral("导入列表: 更新后不产生重复条目"));
            const QVariantList afterUpdate = importLib.comics();
            int updatedChapters = -1;
            QString updatedSourceDir;
            QString updatedSourceVersion;
            for (const QVariant &value : afterUpdate) {
                const QVariantMap map = value.toMap();
                if (map.value(QStringLiteral("title")).toString()
                    == QStringLiteral("测试更新漫画")) {
                    updatedChapters = map.value(QStringLiteral("chapterCount")).toInt();
                    break;
                }
            }
            check(updatedChapters == 2, QStringLiteral("导入列表: 更新后章节数变为 2"));
            {
                QFile indexFile(targetRoot + QStringLiteral("/root.comicindex.private"));
                if (indexFile.open(QIODevice::ReadOnly)) {
                    const QJsonArray comics =
                        QJsonDocument::fromJson(indexFile.readAll())
                            .object()
                            .value(QStringLiteral("comics"))
                            .toArray();
                    for (const QJsonValue &value : comics) {
                        const QJsonObject entry = value.toObject();
                        if (entry.value(QStringLiteral("title")).toString()
                            == QStringLiteral("测试更新漫画")) {
                            updatedSourceDir = entry.value(QStringLiteral("sourceDir")).toString();
                            updatedSourceVersion =
                                entry.value(QStringLiteral("sourceVersion")).toString();
                            break;
                        }
                    }
                }
            }
            check(updatedSourceDir == QStringLiteral("srcA"),
                  QStringLiteral("导入列表: 更新条目记录来源目录"));
            check(updatedSourceVersion.size() == 64,
                  QStringLiteral("导入列表: 更新条目记录来源哈希"));
            check(importLib.importCandidates()
                          .at(candidateIndex(QStringLiteral("测试更新漫画")))
                          .toMap()
                          .value(QStringLiteral("statusText"))
                          .toString()
                      == QStringLiteral("已导入"),
                  QStringLiteral("导入列表: 更新后状态回到已导入"));

            // 跟随下载工具配置：读取 comic_web_settings.json 的 save_dir
            const QString settingsFile =
                workDir + QStringLiteral("/comic-tools/comic_web_settings.json");
            QDir().mkpath(workDir + QStringLiteral("/comic-tools"));
            QJsonObject settings;
            settings.insert(QStringLiteral("save_dir"), sourceRoot);
            check(writeJsonFile(settingsFile, settings),
                  QStringLiteral("导入列表: 写下载工具配置"));
            qputenv("ALBUM_COMIC_SETTINGS", settingsFile.toUtf8());

            album::ComicLibrary autoLib(workDir + QStringLiteral("/comic_auto_import_data"));
            autoLib.setRootPath(targetRoot);
            check(autoLib.importSourcePath() == QDir::cleanPath(sourceRoot),
                  QStringLiteral("导入列表: 自动跟随下载工具目录"));
            autoLib.refreshImportCandidates();
            check(autoLib.importCandidates().size() == 3,
                  QStringLiteral("导入列表: 按配置列出来源 3 部"));

            // 下载工具改目录后，点刷新应重新读配置
            settings.insert(QStringLiteral("save_dir"), targetRoot);
            check(writeJsonFile(settingsFile, settings),
                  QStringLiteral("导入列表: 修改下载工具配置"));
            autoLib.refreshImportCandidates();
            check(autoLib.importSourcePath() == QDir::cleanPath(targetRoot),
                  QStringLiteral("导入列表: 刷新后跟随新下载目录"));
            check(autoLib.importCandidates().size() == 3,
                  QStringLiteral("导入列表: 刷新后列出新目录 3 部"));
            qunsetenv("ALBUM_COMIC_SETTINGS");
        }

        // 15) 整部漫画删除：后台执行，带文件级进度，不阻塞调用线程
        {
            const QString comicRoot = workDir + QStringLiteral("/comic_delete");
            QDir().mkpath(comicRoot + QStringLiteral("/comicD/c1"));

            auto writeJsonFile = [](const QString &path, const QJsonObject &obj) {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
                file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
                return true;
            };

            QJsonObject entry;
            entry.insert(QStringLiteral("title"), QStringLiteral("删除进度测试漫画"));
            entry.insert(QStringLiteral("dir"), QStringLiteral("comicD"));
            entry.insert(QStringLiteral("chapters"), QStringLiteral("chD.chapterindex.private"));
            QJsonArray comicsJson;
            comicsJson.append(entry);
            QJsonObject rootJson;
            rootJson.insert(QStringLiteral("version"), 1);
            rootJson.insert(QStringLiteral("comics"), comicsJson);
            check(writeJsonFile(comicRoot + QStringLiteral("/root.comicindex.private"), rootJson),
                  QStringLiteral("删除进度: 写总索引"));

            QJsonObject chapter;
            chapter.insert(QStringLiteral("number"), 1);
            chapter.insert(QStringLiteral("label"), QStringLiteral("第1章"));
            chapter.insert(QStringLiteral("dir"), QStringLiteral("c1"));
            QJsonArray pages;
            for (int i = 1; i <= 120; ++i)
                pages.append(QStringLiteral("p%1.image.private").arg(i, 4, 10, QLatin1Char('0')));
            chapter.insert(QStringLiteral("pages"), pages);
            QJsonArray chaptersJson;
            chaptersJson.append(chapter);
            QJsonObject chapterRoot;
            chapterRoot.insert(QStringLiteral("version"), 1);
            chapterRoot.insert(QStringLiteral("chapters"), chaptersJson);
            check(writeJsonFile(
                      comicRoot + QStringLiteral("/comicD/chD.chapterindex.private"), chapterRoot),
                  QStringLiteral("删除进度: 写章节索引"));
            for (int i = 1; i <= 120; ++i) {
                QFile page(comicRoot
                           + QStringLiteral("/comicD/c1/p%1.image.private")
                                 .arg(i, 4, 10, QLatin1Char('0')));
                if (!page.open(QIODevice::WriteOnly))
                    break;
                page.write("delete-progress-test");
            }

            album::ComicLibrary deleteLib(workDir + QStringLiteral("/comic_delete_data"));
            deleteLib.setRootPath(comicRoot);
            check(deleteLib.comics().size() == 1, QStringLiteral("删除进度: 初始能看到 1 部"));

            bool started = false;
            bool finished = false;
            int maxProgress = -1;
            QString finalStatus;
            QEventLoop loop;
            QObject::connect(&deleteLib, &album::ComicLibrary::deleteProgressChanged, &loop,
                             [&]() { maxProgress = qMax(maxProgress, deleteLib.deleteProgress()); });
            QObject::connect(&deleteLib, &album::ComicLibrary::deletingChanged, &loop, [&]() {
                if (deleteLib.deleting())
                    started = true;
                else if (started)
                    loop.quit();
            });
            QTimer::singleShot(15000, &loop, &QEventLoop::quit);
            deleteLib.deleteComic(0);
            check(deleteLib.deleting(), QStringLiteral("删除进度: 调用后立刻进入删除状态"));
            check(!finished, QStringLiteral("删除进度: deleteComic 不阻塞调用线程"));
            loop.exec();
            finished = !deleteLib.deleting();
            finalStatus = deleteLib.deleteStatus();

            check(finished, QStringLiteral("删除进度: 后台删除完成"));
            check(!QFileInfo::exists(comicRoot + QStringLiteral("/comicD")),
                  QStringLiteral("删除进度: 漫画目录已删除"));
            check(deleteLib.comics().isEmpty(), QStringLiteral("删除进度: 列表刷新后为空"));
            check(maxProgress == 100, QStringLiteral("删除进度: 进度最终到 100%"));
            check(finalStatus.contains(QStringLiteral("已删除")),
                  QStringLiteral("删除进度: 完成提示包含已删除"));
        }

    }

    // ---------------- 清理 ----------------
    db.close();
    QDir(workDir).removeRecursively();

    *g_out << "\n== 结果: "
           << (g_failed == 0 ? QStringLiteral("全部通过")
                             : QStringLiteral("%1 项失败").arg(g_failed))
           << " ==\n";
    *g_out << "日志: " << logPath << "\n";
    g_out = nullptr;
    ts.flush();
    logFile.close();
    return g_failed;
}

} // namespace album
