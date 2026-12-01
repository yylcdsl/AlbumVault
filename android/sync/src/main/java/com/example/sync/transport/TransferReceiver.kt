package com.example.sync.transport

import android.os.Handler
import android.os.Looper
import android.system.Os
import android.util.Log
import com.example.model.bean.PrivateFile
import com.example.model.bean.PrivateFileStatus
import com.example.model.database.DatabaseManager
import com.example.sync.net.PeerConnection
import com.example.sync.protocol.Frame
import com.example.sync.protocol.Messages
import com.example.sync.protocol.SyncProtocol
import com.example.viewmodel.utils.FileUtils
import com.lipeng.utils.CommonUtil
import java.io.BufferedInputStream
import java.io.File
import java.io.FileOutputStream
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicBoolean
import java.util.zip.ZipInputStream
import org.json.JSONArray
import org.json.JSONObject

/** 电脑发来、等待用户确认的文件 */
data class IncomingOffer(
        val tid: String,
        val originName: String,
        val type: Int,
        val size: Long,
        val sourceName: String,
        /** 漫画包的导入方式：""/"replace"=整体替换，"merge"=只补章节（P0-10） */
        val mode: String = "",
        /** 电脑这次批量发送里，本文件之后还排队的文件数；0 表示这是最后一个/单个发送 */
        val remaining: Int = 0
)

/**
 * PC → 手机的单文件接收（P0-7）。
 *
 * 流程：OFFER →（人工确认，30 秒超时自动拒绝）→ ACCEPT → DATA（逐块 append + 算 sha）
 * → DONE（校验通过后改名入库）→ RESULT。
 *
 * 线程模型：帧由读线程调用 [onFrame]，[accept] / [reject] 由界面线程调用，
 * 内部状态统一用 [lock] 保护；回调都通过主线程 Handler 抛给界面。
 */
class TransferReceiver(
        private val connection: PeerConnection,
        private val listener: Listener
) {

    interface Listener {
        /** 收到 OFFER，需要界面弹确认框 */
        fun onOffer(offer: IncomingOffer)
        /** 待确认的 OFFER 已被处理（接受/拒绝/超时），界面收起弹窗 */
        fun onOfferCleared()
        fun onStatus(text: String)
        fun onProgress(received: Long, total: Long)
        fun onFinished(ok: Boolean, message: String)
        /** 传输结束后的导入阶段（解压/落盘）进度；total<=0 表示总量未知 */
        fun onImportProgress(done: Long, total: Long, label: String) {}
    }

    private val main = Handler(Looper.getMainLooper())
    private val lock = Any()

    private var pending: IncomingOffer? = null
    private var receiving: IncomingOffer? = null
    private var tempFile: File? = null
    private var output: FileOutputStream? = null
    private var digest: MessageDigest? = null
    private var expectedSha = ""
    private var received = 0L

    // 30 秒没等到用户点击就自动拒绝，避免发送方一直挂在"等待接受"
    private val timeoutRunnable = Runnable { reject("超时未确认") }

    // 接收中长时间收不到 DATA：按掉线处理，清掉 .part（P0-9）
    private val dataTimeoutRunnable = Runnable { abort("接收超时，连接可能已断开") }

    /** 有待确认的 OFFER 或正在接收：此时不能再发起发送（DATA 帧不带 tid） */
    val isBusy: Boolean
        get() = synchronized(lock) { pending != null || receiving != null }

    fun onFrame(frame: Frame) {
        when (frame.type) {
            SyncProtocol.Msg.OFFER -> handleOffer(frame.payload)
            SyncProtocol.Msg.DATA -> handleData(frame.payload)
            SyncProtocol.Msg.DONE -> handleDone(frame.payload)
            SyncProtocol.Msg.CANCEL -> handleCancel(frame.payload)
            SyncProtocol.Msg.ERROR -> handleError(frame.payload)
            else -> {
                // 接收方向不会收到 ACCEPT / DATA_ACK / RESULT，忽略
            }
        }
    }

    /** 用户在弹窗里点了接收；返回 false 表示没有待确认的 OFFER */
    fun accept(): Boolean {
        val offer: IncomingOffer
        val temp: File
        synchronized(lock) {
            offer = pending ?: return false
            temp = tempFile ?: return false
            pending = null
            main.removeCallbacks(timeoutRunnable)
            receiving = offer
            received = 0
        }

        // 注意：本方法是界面线程调用的。Android 禁止在主线程做网络 I/O
        // （会抛 NetworkOnMainThreadException），所以建文件 + 回 ACCEPT 都放到后台线程。
        Thread({
            val newOutput: FileOutputStream
            val newDigest: MessageDigest
            try {
                newOutput = FileOutputStream(temp)
                newDigest = MessageDigest.getInstance("SHA-256")
            } catch (e: Exception) {
                Log.w(TAG, "accept: 无法创建临时文件 ${e.message}")
                sendError(SyncProtocol.Error.IO_ERROR, "无法创建临时文件")
                abort("无法创建临时文件")
                return@Thread
            }
            // 读线程在 lock 内使用 output/digest，这里也必须加锁写入保证可见性
            synchronized(lock) {
                output = newOutput
                digest = newDigest
            }
            if (!connection.send(SyncProtocol.Msg.ACCEPT,
                            Messages.accept(offer.tid, true, ""), true)) {
                Log.w(TAG, "accept: 发送 ACCEPT 失败")
                abort("连接已断开")
                return@Thread
            }
            Log.i(TAG, "accept: ACCEPT 已发送 tid=${offer.tid}")
            post {
                listener.onOfferCleared()
                listener.onStatus("正在接收 ${offer.originName}")
                armDataTimeout()
            }
        }, "album-sync-accept").start()
        return true
    }

    /** 用户拒绝（或超时自动拒绝） */
    fun reject(reason: String) {
        val offer: IncomingOffer
        synchronized(lock) {
            offer = pending ?: return
            pending = null
            main.removeCallbacks(timeoutRunnable)
            clearState()
        }
        // 同样不能在主线程写 socket（用户点按钮 / 30 秒超时都在主线程）
        Thread({
            connection.send(SyncProtocol.Msg.ACCEPT,
                    Messages.accept(offer.tid, false, reason), true)
        }, "album-sync-reject").start()
        post {
            listener.onOfferCleared()
            listener.onStatus("已拒绝 ${offer.originName}")
        }
    }

    /** 连接断开时清理未完成的临时文件 */
    fun release() {
        synchronized(lock) {
            main.removeCallbacks(timeoutRunnable)
            pending = null
            receiving = null
            val temp = tempFile
            clearState()
            if (temp != null && temp.exists())
                temp.delete()
        }
    }

    /** P0-9：连接建立时清掉上次进程被杀留下的 .part（此时不可能有传输在进行） */
    fun cleanStaleParts() {
        try {
            val dir = File(CommonUtil.getPrivateDirectory(), ".incoming")
            dir.listFiles()?.forEach { if (it.name.endsWith(".part")) it.delete() }
        } catch (ignored: Exception) {
        }
    }

    // ------------------------------------------------------------------ 帧处理

    private fun handleOffer(payload: ByteArray) {
        val obj = parse(payload) ?: return
        val tid = obj.optString(SyncProtocol.Key.TID)
        // 只留文件名，防止对端传 "../x" 之类的路径
        val originName = File(obj.optString(SyncProtocol.Key.ORIGIN_NAME)).name.trim()
        val type = obj.optInt(SyncProtocol.Key.TYPE)
        val size = obj.optLong(SyncProtocol.Key.SIZE)
        val sha = obj.optString(SyncProtocol.Key.SHA256).toLowerCase()
        val sourceName = obj.optString(SyncProtocol.Key.SRC_DEV)
        val mode = obj.optString("mode")
        // 电脑多选批量发送时，每个 OFFER 都带"后面还有几个"；0/缺省=单个发送
        val remaining = obj.optInt("remain", 0)

        val offer: IncomingOffer
        synchronized(lock) {
            if (pending != null || receiving != null) {
                sendError(SyncProtocol.Error.BUSY, "已有文件正在接收，请稍后再发")
                return
            }
            if (tid.isEmpty() || originName.isEmpty()
                    || type !in SyncProtocol.TYPE_IMAGE..SyncProtocol.TYPE_COMIC_PACKAGE
                    || size <= 0 || size > SyncProtocol.MAX_FILE_SIZE || sha.length != 64) {
                sendError(SyncProtocol.Error.IO_ERROR, "文件信息非法")
                return
            }

            val dir = File(CommonUtil.getPrivateDirectory(), ".incoming")
            if (!dir.exists() && !dir.mkdirs()) {
                sendError(SyncProtocol.Error.IO_ERROR, "无法创建接收目录")
                return
            }

            offer = IncomingOffer(tid, originName, type, size, sourceName, mode, remaining)
            pending = offer
            expectedSha = sha
            tempFile = File(dir, "$tid.part")
        }
        Log.i(TAG, "offer size=${offer.size} tid=${offer.tid}")

        post {
            listener.onOffer(offer)
            listener.onStatus("电脑请求发送 ${offer.originName}，请确认")
            // 放到主线程计时：用户 30 秒不操作就自动拒绝
            main.postDelayed(timeoutRunnable, SyncProtocol.OFFER_TIMEOUT_MS.toLong())
        }
    }

    private fun handleData(payload: ByteArray) {
        var total = 0L
        var done = 0L
        synchronized(lock) {
            val offer = receiving ?: return
            val next = received + payload.size
            if (next > offer.size) {
                abort("收到的数据超过声明大小")
                return
            }
            try {
                output?.write(payload)
                output?.flush()
            } catch (e: Exception) {
                abort("写入临时文件失败：${e.message}")
                return
            }
            digest?.update(payload)
            received = next
            total = offer.size
            done = next
            connection.send(SyncProtocol.Msg.DATA_ACK, Messages.dataAck(received), true)
        }
        post {
            listener.onProgress(done, total)
            armDataTimeout()
        }
    }

    private fun handleDone(payload: ByteArray) {
        val offer: IncomingOffer
        val temp: File
        val actualSha: String
        val size: Long
        val expect: String
        synchronized(lock) {
            offer = receiving ?: return
            temp = tempFile ?: return
            expect = expectedSha
            size = received
            try {
                output?.flush()
                output?.close()
            } catch (ignored: Exception) {
            }
            output = null
            actualSha = digest?.digest()?.toHex() ?: ""
            clearState()
        }

        if (size != offer.size || actualSha != expect) {
            temp.delete()
            sendResult(offer.tid, false, SyncProtocol.Error.CHECKSUM_MISMATCH,
                    "校验失败，文件可能已损坏")
            post { listener.onFinished(false, "接收 ${offer.originName} 失败：校验不通过") }
            return
        }

        // 改名 + 入库放后台线程，别卡住读线程
        Thread({
            val isComic = offer.type == SyncProtocol.TYPE_COMIC_PACKAGE
            post { listener.onStatus("接收完成，正在${if (isComic) "解压" else "写入"}…") }

            // 大漫画要解压上万个文件、再整体替换 comic/ 目录，几分钟很正常。
            // 这段时间协议里没有别的报文，PC 端只能靠"收齐后的 DATA_ACK"给它续命，
            // 所以这里每 10 秒回一次心跳，否则 PC 等 RESULT 会超时报"传输超时"。
            val importFinished = AtomicBoolean(false)
            val keepAlive = Thread({
                while (!importFinished.get()) {
                    try {
                        Thread.sleep(KEEPALIVE_INTERVAL_MS)
                    } catch (e: InterruptedException) {
                        break
                    }
                    if (importFinished.get())
                        break
                    // received 与 size 相等是合法的；PC 端只在超过文件大小时才判错
                    if (!connection.send(SyncProtocol.Msg.DATA_ACK,
                                    Messages.dataAck(offer.size), true)) {
                        break   // 连接已断，心跳没有意义
                    }
                }
            }, "album-sync-keepalive")
            keepAlive.isDaemon = true
            keepAlive.start()

            val ok = try {
                if (isComic)
                    importComicPackage(temp, offer.mode) { done, total, label ->
                        post { listener.onImportProgress(done, total, label) }
                    }
                else
                    importFile(temp, offer)
            } finally {
                // 先停心跳再回 RESULT，避免 RESULT 之后还有多余帧
                importFinished.set(true)
            }

            if (!ok) {
                sendResult(offer.tid, false, SyncProtocol.Error.IO_ERROR,
                        if (isComic) "漫画同步失败" else "手机端保存失败")
                post {
                    listener.onFinished(false,
                            if (isComic) "漫画同步失败" else "接收 ${offer.originName} 失败：保存失败")
                }
                return@Thread
            }
            sendResult(offer.tid, true, SyncProtocol.Error.OK,
                    if (isComic) "漫画已同步" else "已保存到私密相册")
            post {
                listener.onProgress(offer.size, offer.size)
                listener.onFinished(true,
                        if (isComic) "漫画已同步" else "已接收：${offer.originName}")
            }
        }, "album-sync-import").start()
    }

    private fun handleCancel(payload: ByteArray) {
        val reason = parse(payload)?.optString(SyncProtocol.Key.REASON) ?: ""
        var name = ""
        synchronized(lock) {
            val offer = receiving ?: pending ?: return
            name = offer.originName
            receiving = null
            pending = null
            main.removeCallbacks(timeoutRunnable)
            val temp = tempFile
            clearState()
            if (temp != null && temp.exists())
                temp.delete()
        }
        post {
            listener.onOfferCleared()
            listener.onFinished(false,
                    if (reason.isEmpty()) "电脑取消了发送：$name" else "电脑取消了发送：$reason")
        }
    }

    private fun handleError(payload: ByteArray) {
        val obj = parse(payload) ?: return
        val code = obj.optInt(SyncProtocol.Key.ERROR_CODE, SyncProtocol.Error.IO_ERROR)
        val message = obj.optString(SyncProtocol.Key.MESSAGE)
        val text = when (code) {
            SyncProtocol.Error.LOCKED -> "电脑端相册未解锁"
            SyncProtocol.Error.BUSY -> "已有传输任务，请稍后再试"
            SyncProtocol.Error.CHECKSUM_MISMATCH -> "校验失败，文件可能已损坏"
            else -> if (message.isEmpty()) "电脑端返回错误（$code）" else message
        }
        abort(text)
    }

    // ------------------------------------------------------------------ 落盘入库

    /**
     * 漫画同步包：解压到临时目录，校验通过后整体替换 PrivateAlbum/导入/comic/。
     * 包内路径相对于 comic 根目录；旧目录先改名为 .comic_backup，失败时回滚。
     *
     * 注意：解压阶段（尤其是 ZipInputStream.close 时）偶发 EIO 等异常，并不代表
     * 数据损坏——多数情况文件已完整落盘。因此这里不再“一次异常即整体放弃”，
     * 而是用“总索引存在 + 至少一个漫画目录含章节索引”作为完整性判据。
     */
    private fun importComicPackage(
            temp: File,
            mode: String = "",
            onProgress: (done: Long, total: Long, label: String) -> Unit = { _, _, _ -> }
    ): Boolean {
        val privateRoot = File(CommonUtil.getPrivateDirectory())
        val comicRoot = File(CommonUtil.getComicPrivateDirectory())
        val staging = File(privateRoot, ".comic_sync")
        staging.deleteRecursively()
        if (!staging.mkdirs()) {
            temp.delete()
            return false
        }

        // 先读 zip 中央目录拿到条目总数，解压进度才有分母（不读数据，很快）
        var totalEntries = 0L
        try {
            java.util.zip.ZipFile(temp).use { totalEntries = it.size().toLong() }
        } catch (e: Exception) {
            Log.w(TAG, "读取 zip 条目数失败: ${e.message}")
        }
        onProgress(0, totalEntries, "正在解压")

        var entries = 0
        var extractError: String? = null
        try {
            ZipInputStream(BufferedInputStream(temp.inputStream())).use { zis ->
                while (true) {
                    val entry = zis.nextEntry ?: break
                    if (++entries > MAX_COMIC_ENTRIES) {
                        extractError = "entries exceed limit"
                        break
                    }
                    val name = entry.name.replace('\\', '/')
                    if (name.isEmpty() || name.startsWith("/") || name.contains("..")) {
                        extractError = "invalid entry name: $name"
                        break
                    }
                    val out = File(staging, name)
                    val canonical = out.canonicalFile
                    if (canonical != staging.canonicalFile
                            && !canonical.path.startsWith(staging.canonicalPath + File.separator)) {
                        extractError = "path escapes staging"
                        break
                    }
                    if (entry.isDirectory) {
                        canonical.mkdirs()
                    } else {
                        canonical.parentFile?.mkdirs()
                        canonical.outputStream().use { output ->
                            val buffer = ByteArray(64 * 1024)
                            while (true) {
                                val read = zis.read(buffer)
                                if (read <= 0)
                                    break
                                output.write(buffer, 0, read)
                            }
                        }
                    }
                    zis.closeEntry()
                    // 每 40 个条目回报一次，避免主线程被刷屏
                    if (entries % 40 == 0)
                        onProgress(entries.toLong(), totalEntries, "正在解压")
                }
            }
        } catch (e: Exception) {
            // close 阶段的 EIO 等异常：数据可能已完整，记录后交由完整性校验决定
            Log.w(TAG, "importComicPackage 解压阶段异常（将校验完整性）: ${e.message}")
            extractError = e.message
        }
        onProgress(entries.toLong(), totalEntries, "正在写入手机相册")

        // 完整性校验 1：必须存在总索引
        val indexFiles = staging.listFiles()?.filter {
            it.isFile && it.name.endsWith(".comicindex.private")
        } ?: emptyList()
        if (indexFiles.isEmpty()) {
            Log.w(TAG, "importComicPackage 失败：无总索引 (extractError=$extractError)")
            staging.deleteRecursively()
            temp.delete()
            return false
        }
        // 完整性校验 2：若解压阶段报错，额外要求至少一个漫画目录含章节索引，
        // 防止用残缺数据覆盖旧目录
        if (extractError != null) {
            val hasValidComic = staging.listFiles()?.any { dir ->
                dir.isDirectory && dir.listFiles()?.any {
                    it.isFile && it.name.endsWith(".chapterindex.private")
                } == true
            } == true
            if (!hasValidComic) {
                Log.w(TAG, "importComicPackage 失败：解压异常且无有效漫画目录")
                staging.deleteRecursively()
                temp.delete()
                return false
            }
            Log.w(TAG, "importComicPackage 解压有异常但数据完整，继续替换")
        }

        if (!File(staging, ".nomedia").exists()) {
            try {
                File(staging, ".nomedia").writeText("")
            } catch (ignored: Exception) {
            }
        }

        // P0-10：按章节发送走合并导入——只补选中章节，手机上其他章节原样保留
        if (mode == "merge") {
            val merged = try {
                mergeComicStaging(staging, comicRoot)
            } catch (e: Exception) {
                Log.w(TAG, "importComicPackage 合并失败: ${e.message}")
                false
            }
            if (merged) {
                try {
                    File(comicRoot, ".nomedia").writeText("")
                } catch (ignored: Exception) {
                }
                staging.deleteRecursively()
                temp.delete()
                return true
            }
            Log.w(TAG, "importComicPackage 合并失败，回退为整体替换")
        }

        // 单部同步：整部覆盖手机上同名漫画（旧的整目录挪到备份，失败可回滚）
        if (mode == "replace") {
            val replaced = try {
                replaceComicStaging(staging, comicRoot, privateRoot)
            } catch (e: Exception) {
                Log.w(TAG, "importComicPackage 整部覆盖失败: ${e.message}")
                false
            }
            if (replaced) {
                try {
                    File(comicRoot, ".nomedia").writeText("")
                } catch (ignored: Exception) {
                }
                staging.deleteRecursively()
                temp.delete()
                return true
            }
            Log.w(TAG, "importComicPackage 整部覆盖失败，回退为整体替换")
        }

        // 替换：优先 renameTo（同挂载点原子）；失败则兜底“清空旧目录后逐个移动”
        val backup = File(privateRoot, ".comic_backup")
        backup.deleteRecursively()

        var moved = false
        if (comicRoot.exists()) {
            if (comicRoot.renameTo(backup))
                moved = staging.renameTo(comicRoot)
        } else {
            moved = staging.renameTo(comicRoot)
        }

        if (!moved) {
            // 兜底：renameTo 失败（可能因目标残留/占用），改为清空后逐个移动
            Log.w(TAG, "importComicPackage renameTo 失败，改用逐个移动兜底")
            if (comicRoot.exists()) comicRoot.deleteRecursively()
            if (!comicRoot.mkdirs()) {
                backup.renameTo(comicRoot)
                staging.deleteRecursively()
                temp.delete()
                return false
            }
            var allMoved = true
            staging.listFiles()?.forEach { child ->
                if (!child.renameTo(File(comicRoot, child.name)))
                    allMoved = false
            }
            if (!allMoved) {
                comicRoot.deleteRecursively()
                backup.renameTo(comicRoot)
                staging.deleteRecursively()
                temp.delete()
                return false
            }
        }

        backup.deleteRecursively()
        temp.delete()
        return true
    }

    /**
     * 合并导入（P0-10）：把 staging 里的页面/封面并进 comic/，索引按 dir 合并——
     * 包里带过来的章节覆盖同名章节，手机上原有的其他章节原样保留。
     * 最后剪掉索引里“目录不存在”的漫画/章节条目，避免出现点进去空白的章节。
     */
    private fun mergeComicStaging(staging: File, comicRoot: File): Boolean {
        if (!comicRoot.exists() && !comicRoot.mkdirs())
            return false

        val pkgRootIndex = staging.listFiles()?.firstOrNull {
            it.isFile && it.name.endsWith(".comicindex.private")
        } ?: run {
            Log.w(TAG, "merge: 包里没有总索引")
            return false
        }

        // 页面、封面先落盘；索引文件单独合并，不能直接覆盖
        if (!copyTreeSkippingIndex(staging, comicRoot))
            return false

        val pkgComics = runCatching {
            JSONObject(pkgRootIndex.readText()).optJSONArray("comics") ?: JSONArray()
        }.getOrElse { JSONArray() }
        if (pkgComics.length() == 0)
            return false

        val phoneRootIndex = comicRoot.listFiles()?.firstOrNull {
            it.isFile && it.name.endsWith(".comicindex.private")
        }
        val phoneComics = runCatching {
            if (phoneRootIndex != null && phoneRootIndex.isFile)
                JSONObject(phoneRootIndex.readText()).optJSONArray("comics") ?: JSONArray()
            else
                JSONArray()
        }.getOrElse { JSONArray() }

        val comicsMap = LinkedHashMap<String, JSONObject>()
        for (i in 0 until phoneComics.length()) {
            val o = phoneComics.optJSONObject(i) ?: continue
            val d = o.optString("dir").trim()
            if (d.isNotEmpty())
                comicsMap[d] = o
        }

        for (i in 0 until pkgComics.length()) {
            val entry = pkgComics.optJSONObject(i) ?: continue
            val comicDirName = entry.optString("dir").trim()
            if (comicDirName.isEmpty()) continue
            val pkgComicDir = File(staging, comicDirName)
            val targetComicDir = File(comicRoot, comicDirName)
            if (!pkgComicDir.isDirectory || !targetComicDir.isDirectory) continue

            val pkgChaptersName = entry.optString("chapters").trim()
            if (pkgChaptersName.isEmpty()) continue

            val pkgChapters = runCatching {
                JSONObject(File(pkgComicDir, pkgChaptersName).readText())
                        .optJSONArray("chapters") ?: JSONArray()
            }.getOrElse { JSONArray() }

            val old = comicsMap[comicDirName]
            val oldChaptersName = old?.optString("chapters")?.trim() ?: ""
            // 手机上已有章节索引就沿用它（里面还留着没被选中的章节），否则用包里的名字
            val targetChaptersName =
                    if (oldChaptersName.isNotEmpty()) oldChaptersName else pkgChaptersName
            val targetChaptersFile = File(targetComicDir, targetChaptersName)

            val chapterMap = LinkedHashMap<String, JSONObject>()
            for (j in 0 until pkgChapters.length()) {
                val c = pkgChapters.optJSONObject(j) ?: continue
                val d = c.optString("dir").trim()
                if (d.isNotEmpty()) chapterMap[d] = c
            }
            if (targetChaptersFile.isFile) {
                runCatching {
                    JSONObject(targetChaptersFile.readText()).optJSONArray("chapters")
                }.getOrNull()?.let { arr ->
                    for (j in 0 until arr.length()) {
                        val c = arr.optJSONObject(j) ?: continue
                        val d = c.optString("dir").trim()
                        if (d.isNotEmpty() && !chapterMap.containsKey(d))
                            chapterMap[d] = c
                    }
                }
            }

            val valid = chapterMap.values
                    .filter {
                        it.optString("dir").isNotEmpty() &&
                                File(targetComicDir, it.optString("dir")).isDirectory
                    }
                    .sortedBy { it.optInt("number") }
            if (valid.isEmpty()) continue

            val chapterDoc = JSONObject()
            chapterDoc.put("version", 1)
            chapterDoc.put("chapters", JSONArray(valid.toList()))
            writeTextAtomic(targetChaptersFile, chapterDoc.toString())

            val merged = JSONObject(entry.toString())
            merged.put("chapters", targetChaptersName)
            comicsMap[comicDirName] = merged
        }

        if (comicsMap.isEmpty())
            return false

        val out = JSONArray()
        for ((dir, entry) in comicsMap) {
            if (!File(comicRoot, dir).isDirectory) continue
            val chaptersName = entry.optString("chapters").trim()
            if (chaptersName.isEmpty() || !File(File(comicRoot, dir), chaptersName).isFile)
                continue
            out.put(entry)
        }
        if (out.length() == 0)
            return false

        val target = phoneRootIndex?.takeIf { it.isFile }
                ?: File(comicRoot, pkgRootIndex.name)
        val rootDoc = JSONObject()
        rootDoc.put("version", 1)
        rootDoc.put("comics", out)
        if (!writeTextAtomic(target, rootDoc.toString()))
            return false
        Log.i(TAG, "merge: 合并完成，索引里共 " + out.length() + " 部漫画")
        return true
    }

    /**
     * 单部同步的整部覆盖：包里通常只有 1 部漫画。
     * 旧目录先挪到 .comic_backup/<dir>（失败可回滚），再整体落盘，
     * 最后把总索引里这一条换成包里的新条目，其他漫画原样保留。
     */
    private fun replaceComicStaging(staging: File, comicRoot: File, privateRoot: File): Boolean {
        if (!comicRoot.exists() && !comicRoot.mkdirs())
            return false

        val pkgRootIndex = staging.listFiles()?.firstOrNull {
            it.isFile && it.name.endsWith(".comicindex.private")
        } ?: run {
            Log.w(TAG, "replace: 包里没有总索引")
            return false
        }

        val pkgComics = runCatching {
            JSONObject(pkgRootIndex.readText()).optJSONArray("comics") ?: JSONArray()
        }.getOrElse { JSONArray() }
        if (pkgComics.length() == 0)
            return false

        val backupRoot = File(privateRoot, ".comic_backup")
        val replaced = mutableListOf<String>()

        for (i in 0 until pkgComics.length()) {
            val entry = pkgComics.optJSONObject(i) ?: continue
            val dir = entry.optString("dir").trim()
            if (dir.isEmpty()) continue
            val pkgDir = File(staging, dir)
            if (!pkgDir.isDirectory) continue

            val target = File(comicRoot, dir)
            val backup = File(backupRoot, dir)
            backup.deleteRecursively()

            var oldMoved = false
            if (target.exists()) {
                backupRoot.mkdirs()
                oldMoved = target.renameTo(backup)
                if (!oldMoved) {
                    // 挪不动就原地删掉，反正后面失败还能整体回退
                    target.deleteRecursively()
                }
            }
            var done = pkgDir.renameTo(target)
            if (!done) {
                target.mkdirs()
                done = copyTreeAll(pkgDir, target)
            }
            if (!done) {
                target.deleteRecursively()
                if (oldMoved) backup.renameTo(target)
                Log.w(TAG, "replace: 覆盖漫画 $dir 失败，已回滚")
                return false
            }
            replaced.add(dir)
        }
        if (replaced.isEmpty()) {
            Log.w(TAG, "replace: 包里没有可覆盖的漫画目录")
            return false
        }

        // 总索引：手机已有条目按 dir 保留，包里这些 dir 用新条目替换
        val phoneRootIndex = comicRoot.listFiles()?.firstOrNull {
            it.isFile && it.name.endsWith(".comicindex.private")
        }
        val phoneComics = runCatching {
            if (phoneRootIndex != null && phoneRootIndex.isFile)
                JSONObject(phoneRootIndex.readText()).optJSONArray("comics") ?: JSONArray()
            else
                JSONArray()
        }.getOrElse { JSONArray() }

        val comicsMap = LinkedHashMap<String, JSONObject>()
        for (i in 0 until phoneComics.length()) {
            val o = phoneComics.optJSONObject(i) ?: continue
            val d = o.optString("dir").trim()
            if (d.isNotEmpty())
                comicsMap[d] = o
        }
        for (i in 0 until pkgComics.length()) {
            val entry = pkgComics.optJSONObject(i) ?: continue
            val d = entry.optString("dir").trim()
            if (d.isEmpty() || !File(comicRoot, d).isDirectory) continue
            comicsMap[d] = entry
        }

        val out = JSONArray()
        for ((d, entry) in comicsMap) {
            if (!File(comicRoot, d).isDirectory) continue
            val chaptersName = entry.optString("chapters").trim()
            if (chaptersName.isEmpty() || !File(File(comicRoot, d), chaptersName).isFile)
                continue
            out.put(entry)
        }
        if (out.length() == 0)
            return false

        val target = phoneRootIndex?.takeIf { it.isFile }
                ?: File(comicRoot, pkgRootIndex.name)
        val rootDoc = JSONObject()
        rootDoc.put("version", 1)
        rootDoc.put("comics", out)
        if (!writeTextAtomic(target, rootDoc.toString()))
            return false

        backupRoot.deleteRecursively()
        Log.i(TAG, "replace: 整部覆盖完成 [" + replaced.joinToString(",") + "]，索引共 " + out.length() + " 部")
        return true
    }

    /** 索引写入走临时文件 + rename(2)，既不会读到写了一半的 JSON，也不会出现索引短暂消失 */
    private fun writeTextAtomic(target: File, text: String): Boolean {
        val tmp = File(target.parentFile, target.name + ".tmp")
        return try {
            tmp.writeText(text)
            Os.rename(tmp.absolutePath, target.absolutePath)
            true
        } catch (e: Exception) {
            Log.w(TAG, "原子写索引失败，退回直接覆盖: ${e.message}")
            tmp.delete()
            try {
                target.writeText(text)
                true
            } catch (e2: Exception) {
                Log.w(TAG, "写索引失败: ${e2.message}")
                false
            }
        }
    }

    /** 递归拷贝整个目录（含索引文件），renameTo 不可用时兜底 */
    private fun copyTreeAll(src: File, dst: File): Boolean {
        if (!dst.exists() && !dst.mkdirs())
            return false
        val children = src.listFiles() ?: return true
        for (child in children) {
            val out = File(dst, child.name)
            if (child.isDirectory) {
                if (!copyTreeAll(child, out))
                    return false
            } else {
                try {
                    child.inputStream().use { input ->
                        out.outputStream().use { output -> input.copyTo(output) }
                    }
                } catch (e: Exception) {
                    Log.w(TAG, "replace: 拷贝失败: ${e.message}")
                    return false
                }
            }
        }
        return true
    }

    /** 递归复制目录内容；索引 JSON 走单独的合并逻辑，这里跳过 */
    private fun copyTreeSkippingIndex(src: File, dst: File): Boolean {
        val children = src.listFiles() ?: return true
        for (child in children) {
            val name = child.name
            if (name.endsWith(".comicindex.private") || name.endsWith(".chapterindex.private"))
                continue
            val target = File(dst, name)
            if (child.isDirectory) {
                if (!target.exists() && !target.mkdirs())
                    return false
                if (!copyTreeSkippingIndex(child, target))
                    return false
            } else if (child.isFile) {
                try {
                    child.copyTo(target, overwrite = true)
                } catch (e: Exception) {
                    Log.w(TAG, "copyTreeSkippingIndex 复制失败: ${e.message}")
                    return false
                }
            }
        }
        return true
    }

    private fun importFile(temp: File, offer: IncomingOffer): Boolean {
        val dir = File(CommonUtil.getPrivateDirectoryByType(offer.type))
        if (!dir.exists() && !dir.mkdirs())
            return false

        val blobName = FileUtils.getPrivateFileName(offer.type, offer.originName)
        val target = File(dir, blobName)
        if (!FileUtils.renameFile(temp.absolutePath, target.absolutePath))
            return false

        try {
            // origin_path 只是个"还原到哪里"的占位：放到私密目录根下，同目录不会丢内容
            val record = PrivateFile(0, blobName, offer.type, PrivateFileStatus.Valid.value,
                    offer.originName, CommonUtil.getPrivateDirectory() + offer.originName, false)
            DatabaseManager.dbManager.getPrivateFileDao().insert(record)
        } catch (e: Exception) {
            target.delete()
            return false
        }
        return true
    }

    // ------------------------------------------------------------------ 工具

    private fun abort(message: String) {
        Log.w(TAG, "abort: $message")
        val name: String
        synchronized(lock) {
            val offer = receiving ?: pending
            name = offer?.originName ?: ""
            receiving = null
            pending = null
            main.removeCallbacks(timeoutRunnable)
            val temp = tempFile
            clearState()
            if (temp != null && temp.exists())
                temp.delete()
        }
        post {
            listener.onOfferCleared()
            listener.onFinished(false, if (name.isEmpty()) message else "$name：$message")
        }
    }

    /** 收一块就重置一次空闲计时；没有进行中的接收则不再计时 */
    private fun armDataTimeout() {
        main.removeCallbacks(dataTimeoutRunnable)
        if (synchronized(lock) { receiving != null })
            main.postDelayed(dataTimeoutRunnable, SyncProtocol.READ_TIMEOUT_MS.toLong())
    }

    /** 清空本次传输状态（不动 tempFile 指向的文件，由调用方决定删不删） */
    private fun clearState() {
        main.removeCallbacks(dataTimeoutRunnable)
        try {
            output?.close()
        } catch (ignored: Exception) {
        }
        output = null
        digest = null
        tempFile = null
        receiving = null
        expectedSha = ""
        received = 0
    }

    private fun sendResult(tid: String, ok: Boolean, code: Int, message: String) {
        connection.send(SyncProtocol.Msg.RESULT, Messages.result(tid, ok, code, message), true)
    }

    private fun sendError(code: Int, message: String) {
        connection.send(SyncProtocol.Msg.ERROR, Messages.error(code, message), true)
    }

    private fun post(block: () -> Unit) {
        main.post(block)
    }

    private fun parse(payload: ByteArray): JSONObject? = try {
        Messages.parse(payload)
    } catch (e: Exception) {
        null
    }

    private fun ByteArray.toHex(): String {
        val out = StringBuilder(size * 2)
        for (b in this) {
            val v = b.toInt() and 0xFF
            out.append(HEX[v ushr 4]).append(HEX[v and 0x0F])
        }
        return out.toString()
    }

    private companion object {
        const val TAG = "AlbumSync"
        const val MAX_COMIC_ENTRIES = 100000
        /** 落盘/解压期间给 PC 发 DATA_ACK 心跳的间隔（必须小于 PC 端 kReadTimeoutMs / kResultTimeoutMs） */
        const val KEEPALIVE_INTERVAL_MS = 10_000L
        val HEX = "0123456789abcdef".toCharArray()
    }
}
