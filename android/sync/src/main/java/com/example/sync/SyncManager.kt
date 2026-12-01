package com.example.sync

import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import androidx.lifecycle.LiveData
import androidx.lifecycle.MutableLiveData
import com.example.sync.discovery.DiscoveredPeer
import com.example.sync.discovery.PeerDiscovery
import com.example.sync.net.PairingManager
import com.example.sync.net.PairingResult
import com.example.sync.net.PeerConnection
import com.example.sync.protocol.Frame
import com.example.sync.protocol.Messages
import com.example.sync.protocol.SyncProtocol
import com.example.sync.security.PairingStore
import com.example.sync.security.PeerRecord
import com.example.sync.transport.IncomingOffer
import com.example.sync.transport.SyncClient
import com.example.sync.transport.TransferReceiver
import java.io.File

/**
 * 同步功能对 UI 的唯一入口：持有连接、把状态切回主线程。
 *
 * P0-6 起支持"手机 → PC"单文件发送；P0-7 起支持"PC → 手机"接收
 * （收到 OFFER 后通过 [incomingOffer] 让界面弹确认框）。
 */
object SyncManager {

    private val stateLive = MutableLiveData(SyncState.IDLE)
    private val statusLive = MutableLiveData("")
    private val progressLive = MutableLiveData(0)
    private val incomingOfferLive = MutableLiveData<IncomingOffer?>()
    private val receivingLive = MutableLiveData<IncomingOffer?>()
    private val importProgressLive = MutableLiveData<ImportProgress?>()
    private val receiveResultLive = MutableLiveData<String?>()
    private val mainHandler = Handler(Looper.getMainLooper())

    private var store: PairingStore? = null
    private var connection: PeerConnection? = null
    private var receiver: TransferReceiver? = null

    /** 已认证后的帧回调（在后台线程触发，调用方自行切线程） */
    @Volatile
    var frameListener: ((Frame) -> Unit)? = null

    /** 发送结束后的一次性回调（主线程）；界面销毁时置空，避免往已销毁的页面弹提示 */
    @Volatile
    var sendResultListener: ((String) -> Unit)? = null

    /** 同一时刻只允许一个发送任务：协议里 DATA 帧不带 tid */
    @Volatile
    private var sending = false

    /**
     * 批量接收中：电脑本次还有文件要发（OFFER 的 remain>0），后续 OFFER 自动接收、不再弹框。
     * 单文件发送时 remain=0，点"接收"只收这一个，不会静默接收以后的文件。
     */
    @Volatile
    private var autoAccept = false
    /** 批量接收进度（"第 2 / 5 个"），单文件时为空 */
    private val batchLabelLive = MutableLiveData<String?>()
    /** 每个文件落盘后触发一次列表刷新（批量时不再逐条 Toast） */
    private val refreshLive = MutableLiveData<Long>()
    /** 批量空档期进度窗的副标题 */
    private val phaseLive = MutableLiveData<String?>()
    private var batchTotal = 1
    private var batchDone = 0
    /** 批量里等下一个 OFFER 的兜底计时：电脑中途不动了就把进度窗收掉 */
    private var batchWaitReset: Runnable? = null

    /** 电脑可能在给下一个大文件算 sha，等半分钟再判"这批没后续了" */
    private const val BATCH_WAIT_MS = 60_000L

    fun init(context: Context) {
        if (store == null) {
            store = PairingStore(context.applicationContext)
        }
    }

    fun state(): LiveData<SyncState> = stateLive

    fun status(): LiveData<String> = statusLive

    /** 发送进度百分比 0-100 */
    fun progress(): LiveData<Int> = progressLive

    /** 电脑发来、等待用户确认的文件；null 表示没有待确认项 */
    fun incomingOffer(): LiveData<IncomingOffer?> = incomingOfferLive

    /** 已点过"接收"、正在传/正在写盘的文件；界面据此显示进度窗 */
    fun receivingOffer(): LiveData<IncomingOffer?> = receivingLive

    /** 传输结束后的解压/落盘进度（total<=0 表示总量未知） */
    fun importProgress(): LiveData<ImportProgress?> = importProgressLive

    /** 接收结束提示，UI 消费后调用 [clearReceiveResult] 收起 */
    fun receiveResult(): LiveData<String?> = receiveResultLive

    /** 批量接收进度文案（"第 2 / 5 个"）；单文件接收时为 null */
    fun batchLabel(): LiveData<String?> = batchLabelLive
    /** 每个文件落盘后的刷新信号，界面收到就刷新私密列表 */
    fun receiveRefresh(): LiveData<Long> = refreshLive

    /** 批量空档期的进度窗副标题（"等待电脑发送下一个文件…"）；null 表示走默认文案 */
    fun receivePhase(): LiveData<String?> = phaseLive

    fun clearReceiveResult() {
        receiveResultLive.value = null
    }

    /**
     * 用户点"接收"。
     *
     * 电脑这次是多选批量发送（OFFER 带 remain>0）时，点一次就代表"全部接收"：
     * 当前文件 + 后面还在排队的文件都会连续接收，不再逐个弹确认框。
     */
    fun acceptIncoming() {
        val offer = incomingOfferLive.value
        if (offer != null && offer.remaining > 0) {
            autoAccept = true
            batchTotal = offer.remaining + 1
            batchDone = 0
        } else {
            autoAccept = false
            batchTotal = 1
            batchDone = 0
        }
        if (receiver?.accept() == true) {
            incomingOfferLive.value = null
            cancelBatchWaitReset()
            startReceivingUi(offer)
        } else {
            resetBatch()
        }
    }

    fun rejectIncoming() {
        receiver?.reject("用户拒绝")
        resetBatch()
        receivingLive.value = null
        importProgressLive.value = null
    }

    /** 进入"正在接收"状态：界面据此弹出进度窗，并在传完后切到解压进度 */
    private fun startReceivingUi(offer: IncomingOffer?) {
        progressLive.value = 0
        importProgressLive.value = null
        phaseLive.value = null
        if (autoAccept) {
            ++batchDone
            batchLabelLive.value = if (batchTotal > 1) "第 $batchDone / $batchTotal 个" else null
        } else {
            batchLabelLive.value = null
        }
        receivingLive.value = offer
    }

    private fun scheduleBatchWaitReset() {
        cancelBatchWaitReset()
        val runnable = Runnable {
            batchWaitReset = null
            if (autoAccept) {
                // 电脑没再发文件（或中途断开），把进度窗收掉并给一条汇总提示
                endBatch("批量接收结束")
            }
        }
        batchWaitReset = runnable
        mainHandler.postDelayed(runnable, BATCH_WAIT_MS)
    }

    private fun cancelBatchWaitReset() {
        batchWaitReset?.let { mainHandler.removeCallbacks(it) }
        batchWaitReset = null
    }

    /** 收尾一批接收：关进度窗、清批量状态、给汇总提示 */
    private fun endBatch(message: String) {
        val done = batchDone
        resetBatch()
        receivingLive.value = null
        importProgressLive.value = null
        receiveResultLive.value = if (done > 1) "已连续接收 $done 个文件" else message
    }

    private fun resetBatch() {
        autoAccept = false
        batchTotal = 1
        batchDone = 0
        cancelBatchWaitReset()
        batchLabelLive.value = null
        phaseLive.value = null
    }

    fun selfDevId(): String = store?.selfDevId ?: ""

    fun lastPeer(): PeerRecord? = store?.lastPeer()

    /** P0-8：局域网内自动发现的电脑列表（界面打开同步面板时开始搜索） */
    fun discoveredPeers(): LiveData<List<DiscoveredPeer>> = PeerDiscovery.peers()

    fun startDiscovery() {
        PeerDiscovery.selfDevId = selfDevId()
        PeerDiscovery.start()
    }

    fun stopDiscovery() {
        PeerDiscovery.stop()
    }

    fun isAuthenticated(): Boolean =
            stateLive.value == SyncState.AUTHENTICATED && connection?.isClosed == false

    /**
     * 连接 PC。
     * @param pairCode 为空表示按"已配对设备"走 AUTH；未配对时会返回 [SyncState.NEED_PAIR]
     */
    fun connect(host: String, port: Int, pairCode: String?) {
        val keyStore = store ?: return
        disconnect()

        publish(SyncState.CONNECTING, "正在连接 $host:$port")

        val thread = Thread({
            val conn = PeerConnection(host, port)
            if (!conn.open()) {
                publish(SyncState.ERROR, "连接失败，请检查 IP、端口与防火墙")
                return@Thread
            }

            publish(SyncState.HANDSHAKING, "正在握手")
            val manager = PairingManager(keyStore, Build.MODEL ?: "Android")
            when (val result = manager.handshake(conn, pairCode, host, port)) {
                is PairingResult.Ready -> {
                    connection = conn
                    val recv = TransferReceiver(conn, object : TransferReceiver.Listener {
                        override fun onOffer(offer: IncomingOffer) {
                            // 批量接收中：电脑连着发，直接收下一个，不再弹确认框
                            if (autoAccept && receiver?.accept() == true) {
                                incomingOfferLive.value = null
                                cancelBatchWaitReset()
                                startReceivingUi(offer)
                                statusLive.value = "自动接收 ${offer.originName}"
                                return
                            }
                            incomingOfferLive.value = offer
                        }

                        override fun onOfferCleared() {
                            incomingOfferLive.value = null
                        }

                        override fun onStatus(text: String) {
                            statusLive.value = text
                        }

                        override fun onProgress(receivedBytes: Long, total: Long) {
                            progressLive.value =
                                    if (total > 0) ((receivedBytes * 100) / total).toInt() else 0
                        }

                        override fun onImportProgress(done: Long, total: Long, label: String) {
                            importProgressLive.value = ImportProgress(done, total, label)
                        }

                        override fun onFinished(ok: Boolean, message: String) {
                            progressLive.value = if (ok) 100 else 0
                            statusLive.value = message
                            if (ok) refreshLive.value = System.currentTimeMillis()
                            val current = receivingLive.value
                            val hasMore = autoAccept && ok && current != null && current.remaining > 0
                            if (hasMore) {
                                // 电脑还有文件要发：进度窗不关、也不弹结果 Toast，等下一个 OFFER 续上
                                importProgressLive.value = null
                                receiveResultLive.value = null
                                phaseLive.value = "等待电脑发送下一个文件…"
                                scheduleBatchWaitReset()
                            } else if (autoAccept) {
                                endBatch(message)
                            } else {
                                receivingLive.value = null
                                importProgressLive.value = null
                                receiveResultLive.value = message
                            }
                        }
                    })
                    receiver = recv
                    // P0-9：上次进程被杀可能留下 .incoming/*.part，连上后就清掉
                    recv.cleanStaleParts()
                    // 平时由接收器处理读线程的帧；发送时临时切给 SyncClient
                    frameListener = { frame -> recv.onFrame(frame) }

                    publish(SyncState.AUTHENTICATED,
                            if (result.paired) "已与 ${result.peerName} 配对" else "已连接 ${result.peerName}")
                    conn.startReader(object : PeerConnection.Listener {
                        override fun onFrame(frame: Frame) {
                            frameListener?.invoke(frame)
                        }

                        override fun onClosed(reason: String) {
                            android.util.Log.w("AlbumSync", "onClosed: $reason")
                            connection = null
                            recv.release()
                            receiver = null
                            // 这里在 album-sync-reader 线程，LiveData 只能用 postValue
                            mainHandler.post { resetBatch() }
                            receivingLive.postValue(null)
                            importProgressLive.postValue(null)
                            publish(SyncState.DISCONNECTED, reason)
                        }
                    })
                }
                is PairingResult.NeedPairCode -> {
                    conn.close("需要配对码")
                    publish(SyncState.NEED_PAIR, "请输入 PC 上显示的 6 位配对码")
                }
                is PairingResult.Failed -> {
                    conn.close(result.message)
                    publish(SyncState.ERROR, result.message)
                }
            }
        }, "album-sync-connect")
        thread.isDaemon = true
        thread.start()
    }

    /** App 解锁/进入前台时调用：已配对过就自动重连，失败不打扰用户 */
    fun onAppUnlocked() {
        if (isAuthenticated() || stateLive.value == SyncState.CONNECTING) return
        val peer = lastPeer() ?: return
        connect(peer.host, peer.port, null)
    }

    /** 批量发送里的一个任务：待发文件 + 原始文件名 + 协议类型（1 图片 / 2 视频 / 3 文档） */
    data class SendTask(val file: File, val originName: String, val type: Int)

    /**
     * 发送单个私密文件到 PC（P0-6）。
     *
     * 调用前必须已通过 [connect] 完成鉴权；本方法立即返回，结果通过
     * [progress] / [sendResult] 抛给 UI。
     *
     * @return false 表示当前没有可用连接（或已有任务在发），原因写在 [status]
     */
    fun sendFile(file: File, originName: String, type: Int): Boolean {
        val conn = connection
        if (conn == null || conn.isClosed || !isAuthenticated()) {
            publishStatus("请先在同步面板连接电脑")
            return false
        }
        if (sending) {
            publishStatus("已有文件正在发送，请稍候")
            return false
        }
        // 正在接收（或等待用户确认）时不能发：DATA 帧不带 tid，两个方向会串
        if (receiver?.isBusy == true) {
            publishStatus("正在接收电脑发来的文件，请稍后再发")
            return false
        }

        sending = true
        progressLive.postValue(0)
        publishStatus("正在向电脑发送 $originName")

        // 发送期间由 SyncClient 独占读线程的帧；此时若电脑发来 OFFER 直接回 BUSY
        val client = SyncClient(conn, selfDevId())
        val recv = receiver
        frameListener = { frame ->
            if (frame.type == SyncProtocol.Msg.OFFER) {
                conn.send(SyncProtocol.Msg.ERROR,
                        Messages.error(SyncProtocol.Error.BUSY, "手机正在发送文件，请稍后再发"), true)
            } else {
                client.onFrame(frame)
            }
        }

        val thread = Thread({
            try {
                client.sendFile(file, originName, type, object : SyncClient.Listener {
                    override fun onAccepted() {
                        publishStatus("电脑已确认，正在传输…")
                    }

                    override fun onProgress(sent: Long, total: Long) {
                        val percent = if (total > 0) ((sent * 100) / total).toInt() else 0
                        progressLive.postValue(percent)
                        publishStatus("正在发送 $percent%")
                    }

                    override fun onFinished(ok: Boolean, message: String) {
                        val text = if (ok) {
                            progressLive.postValue(100)
                            publishStatus("已发送到电脑：$originName")
                            "已发送到电脑：$originName"
                        } else {
                            publishStatus("发送失败：$message")
                            "发送失败：$message"
                        }
                        mainHandler.post { sendResultListener?.invoke(text) }
                    }
                })
            } finally {
                // 发送结束把帧处理权还给常驻接收器
                frameListener = recv?.let { r -> { frame: Frame -> r.onFrame(frame) } }
                sending = false
            }
        }, "album-sync-send")
        thread.isDaemon = true
        thread.start()
        return true
    }

    /**
     * 批量发送到 PC（P0-10）：协议里 DATA 帧不带 tid，同一连接同一时刻只能跑一个传输，
     * 所以这里做成串行队列：一个发完再发下一个；任何一个失败就停下并汇总（避免半成品列表）。
     *
     * 单个任务直接复用 [sendFile]，进度语义与 UI 提示都一样。
     */
    fun sendFiles(tasks: List<SendTask>): Boolean {
        if (tasks.isEmpty()) {
            publishStatus("请先勾选要发送的文件")
            return false
        }
        if (tasks.size == 1) {
            val only = tasks.first()
            return sendFile(only.file, only.originName, only.type)
        }

        val conn = connection
        if (conn == null || conn.isClosed || !isAuthenticated()) {
            publishStatus("请先在同步面板连接电脑")
            return false
        }
        if (sending) {
            publishStatus("已有文件正在发送，请稍候")
            return false
        }
        if (receiver?.isBusy == true) {
            publishStatus("正在接收电脑发来的文件，请稍后再发")
            return false
        }

        val total = tasks.size
        sending = true
        progressLive.postValue(0)
        publishStatus("正在向电脑发送 1/$total：${tasks.first().originName}")

        val client = SyncClient(conn, selfDevId())
        val recv = receiver
        frameListener = { frame ->
            if (frame.type == SyncProtocol.Msg.OFFER) {
                conn.send(SyncProtocol.Msg.ERROR,
                        Messages.error(SyncProtocol.Error.BUSY, "手机正在发送文件，请稍后再发"), true)
            } else {
                client.onFrame(frame)
            }
        }

        val thread = Thread({
            var done = 0
            var failedName: String? = null
            var failedReason = ""
            try {
                for ((index, task) in tasks.withIndex()) {
                    var ok = false
                    var message = ""
                    client.sendFile(task.file, task.originName, task.type,
                            object : SyncClient.Listener {
                                override fun onAccepted() {
                                    publishStatus("电脑已确认，正在传输 ${index + 1}/$total…")
                                }

                                override fun onProgress(sent: Long, fileTotal: Long) {
                                    val percent = if (fileTotal > 0)
                                        ((sent * 100) / fileTotal).toInt() else 0
                                    // 每个文件的权重相同，汇总成 0-100 的整体进度
                                    progressLive.postValue(
                                            ((index * 100 + percent) / total).coerceIn(0, 100))
                                    publishStatus("正在发送 ${index + 1}/$total：$percent%")
                                }

                                override fun onFinished(okResult: Boolean, msg: String) {
                                    ok = okResult
                                    message = msg
                                }
                            })
                    if (!ok) {
                        failedName = task.originName
                        failedReason = message
                        break
                    }
                    done++
                }
            } finally {
                // 发送结束把帧处理权还给常驻接收器
                frameListener = recv?.let { r -> { frame: Frame -> r.onFrame(frame) } }
                sending = false
            }

            val text = if (failedName != null) {
                publishStatus("批量发送中断：已发送 $done/$total")
                "已发送 $done/$total 个，${failedName} 失败：$failedReason"
            } else {
                progressLive.postValue(100)
                publishStatus("已发送 $total 个文件到电脑")
                "已发送 $total 个文件到电脑"
            }
            mainHandler.post { sendResultListener?.invoke(text) }
        }, "album-sync-send")
        thread.isDaemon = true
        thread.start()
        return true
    }

    fun disconnect() {
        receiver?.release()
        receiver = null
        frameListener = null
        connection?.close("主动断开")
        connection = null
        // 可能被后台线程（读线程/连接线程）调到，统一用 postValue
        autoAccept = false
        mainHandler.post { resetBatch() }
        receivingLive.postValue(null)
        importProgressLive.postValue(null)
        if (stateLive.value != SyncState.IDLE) {
            publish(SyncState.IDLE, "已断开")
        }
    }

    private fun publish(newState: SyncState, message: String) {
        mainHandler.post {
            stateLive.value = newState
            statusLive.value = message
        }
    }

    private fun publishStatus(message: String) {
        mainHandler.post { statusLive.value = message }
    }
}
