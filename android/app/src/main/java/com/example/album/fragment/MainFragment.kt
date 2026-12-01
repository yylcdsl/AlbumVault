package com.example.album.fragment

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.text.format.Formatter
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.widget.AppCompatEditText
import androidx.lifecycle.Observer
import androidx.navigation.fragment.findNavController
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.ItemTouchHelper
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.example.album.R
import com.example.album.activity.MainActivity
import com.example.album.adapter.PrivateImageAdapter
import com.example.album.base.BaseBindingFragment
import com.example.album.databinding.FragmentMainBinding
import com.example.model.bean.PrivateFile
import com.example.model.bean.PrivateFileType
import com.example.sync.SyncManager
import com.example.sync.SyncState
import com.example.sync.discovery.DiscoveredPeer
import com.example.sync.protocol.SyncProtocol
import com.example.sync.transport.IncomingOffer
import com.example.viewmodel.MainViewModel
import kotlinx.android.synthetic.main.fragment_main.*
import java.io.File


class MainFragment : BaseBindingFragment<FragmentMainBinding, MainViewModel>() {

    var lastOffset = 0
    var lastPosition = 0
    private var syncDialog: Dialog? = null
    private var incomingDialog: Dialog? = null
    private var receiveProgressDialog: Dialog? = null

    override fun getViewModel() = MainViewModel.getInstance()

    override fun getResourceLayout() = R.layout.fragment_main

    /** 初始化跨端同步：状态回填弹窗 + 已配对则自动重连 */
    private fun initDeviceSync() {
        SyncManager.init(requireContext())
        SyncManager.status().observe(this, Observer { text ->
            syncDialog?.findViewById<TextView>(R.id.tv_sync_status)?.text = text
        })
        SyncManager.state().observe(this, Observer { state ->
            if (state == SyncState.AUTHENTICATED) {
                Toast.makeText(requireContext(), R.string.sync_connected, Toast.LENGTH_SHORT).show()
                syncDialog?.dismiss()
            }
        })
        if (SyncManager.lastPeer() != null) {
            SyncManager.onAppUnlocked()
        }
        // 发送结束后在主线程提示结果（成功/失败各一条，不重复弹）
        SyncManager.sendResultListener = { text ->
            if (isAdded) {
                Toast.makeText(requireContext(), text, Toast.LENGTH_SHORT).show()
            }
        }
        // PC → 手机：电脑发来文件时弹确认框（30 秒不点自动拒绝）
        SyncManager.incomingOffer().observe(this, Observer { offer ->
            if (offer == null) {
                incomingDialog?.dismiss()
            } else {
                showIncomingOffer(offer)
            }
        })
        // 已点"接收"：先显示接收进度窗，传完后同一窗口继续显示解压/写入进度
        SyncManager.receivingOffer().observe(this, Observer { offer ->
            if (offer == null) {
                receiveProgressDialog?.dismiss()
                receiveProgressDialog = null
            } else {
                showReceiveProgress(offer)
            }
        })
        SyncManager.progress().observe(this, Observer { percent ->
            receiveProgressDialog?.let { dialog ->
                dialog.findViewById<ProgressBar>(R.id.pb_receive)?.progress = percent ?: 0
                dialog.findViewById<TextView>(R.id.tv_receive_percent)?.text =
                        "${percent ?: 0}%"
            }
        })
        // 批量接收：进度窗顶部显示"第 2 / 5 个"
        SyncManager.batchLabel().observe(this, Observer { label ->
            receiveProgressDialog?.let { dialog ->
                val tv = dialog.findViewById<TextView>(R.id.tv_receive_batch)
                tv?.text = label ?: ""
                tv?.visibility = if (label.isNullOrEmpty()) View.GONE else View.VISIBLE
            }
        })
        // 批量空档期：显示"等待电脑发送下一个文件…"
        SyncManager.receivePhase().observe(this, Observer { phase ->
            if (phase != null) {
                receiveProgressDialog?.findViewById<TextView>(R.id.tv_receive_phase)?.text = phase
            }
        })
        // 数据传完后的解压/写入阶段：进度条改用文件条目数
        SyncManager.importProgress().observe(this, Observer { p ->
            receiveProgressDialog?.let { dialog ->
                if (p == null) return@let
                val bar = dialog.findViewById<ProgressBar>(R.id.pb_receive)
                val percentText = dialog.findViewById<TextView>(R.id.tv_receive_percent)
                if (p.known) {
                    bar?.isIndeterminate = false
                    bar?.progress = p.percent
                    percentText?.text = "${p.percent}%"
                } else {
                    bar?.isIndeterminate = true
                    percentText?.text = ""
                }
                dialog.findViewById<TextView>(R.id.tv_receive_phase)?.text =
                        if (p.known) "${p.label} ${p.done} / ${p.total}" else p.label
            }
        })
        // 接收结束：提示 + 刷新私密列表（批量时只在最后一个文件后弹一次汇总）
        SyncManager.receiveResult().observe(this, Observer { text ->
            if (text != null && isAdded) {
                Toast.makeText(requireContext(), text, Toast.LENGTH_SHORT).show()
                SyncManager.clearReceiveResult()
            }
        })
        // 每个文件落盘后刷新列表（批量接收时不会逐条弹 Toast）
        SyncManager.receiveRefresh().observe(this, Observer {
            mViewModel.refreshPrivateFiles()
        })
    }

    /** 接收进度窗：文件名 + 进度条 + 百分比 + 当前阶段；批量接收时同一个窗口连续复用 */
    private fun showReceiveProgress(offer: IncomingOffer) {
        val act = activity ?: return
        val existing = receiveProgressDialog
        if (existing != null && existing.isShowing) {
            // 电脑还在发下一个：复用窗口，只换文件名、把进度归零
            existing.findViewById<TextView>(R.id.tv_receive_name)?.text = offer.originName
            existing.findViewById<ProgressBar>(R.id.pb_receive)?.apply {
                isIndeterminate = false
                progress = 0
            }
            existing.findViewById<TextView>(R.id.tv_receive_percent)?.text = "0%"
            existing.findViewById<TextView>(R.id.tv_receive_phase)?.text =
                    getString(R.string.sync_phase_transfer)
            val label = SyncManager.batchLabel().value
            existing.findViewById<TextView>(R.id.tv_receive_batch)?.apply {
                text = label ?: ""
                visibility = if (label.isNullOrEmpty()) View.GONE else View.VISIBLE
            }
            return
        }
        receiveProgressDialog?.dismiss()
        val dialog = Dialog(act, R.style.RenameDialog)
        dialog.setContentView(R.layout.dialog_sync_progress)
        dialog.setCancelable(false)
        dialog.findViewById<TextView>(R.id.tv_receive_name)?.text = offer.originName
        dialog.findViewById<ProgressBar>(R.id.pb_receive)?.progress = 0
        dialog.findViewById<TextView>(R.id.tv_receive_percent)?.text = "0%"
        dialog.findViewById<TextView>(R.id.tv_receive_phase)?.text =
                getString(R.string.sync_phase_transfer)
        val label = SyncManager.batchLabel().value
        dialog.findViewById<TextView>(R.id.tv_receive_batch)?.apply {
            text = label ?: ""
            visibility = if (label.isNullOrEmpty()) View.GONE else View.VISIBLE
        }
        dialog.show()
        dialog.window?.setLayout(
                (act.resources.displayMetrics.widthPixels * 0.85f).toInt(),
                ViewGroup.LayoutParams.WRAP_CONTENT)
        receiveProgressDialog = dialog
    }

    /** 电脑发来文件的确认框：来源 + 文件名 + 大小，人工点"接收"后才开始传输 */
    private fun showIncomingOffer(offer: IncomingOffer) {
        val ctx = context ?: return
        incomingDialog?.dismiss()
        val sizeText = Formatter.formatFileSize(ctx, offer.size)
        val source = SyncManager.lastPeer()?.name ?: "电脑"
        val isComic = offer.type == SyncProtocol.TYPE_COMIC_PACKAGE
        // 按章节发送时是“合并导入”，不会覆盖手机上的其他章节
        val isMerge = isComic && offer.mode == "merge"
        val dialog = AlertDialog.Builder(ctx)
                .setTitle(if (isComic) R.string.sync_comic_title else R.string.sync_incoming_title)
                .setMessage(buildIncomingMessage(offer, source, sizeText, isComic, isMerge))
                .setPositiveButton(R.string.sync_incoming_accept) { _, _ ->
                    // 电脑多选批量发送时，这一个"接收"就等于全部接收
                    SyncManager.acceptIncoming()
                }
                .setNegativeButton(R.string.sync_incoming_reject) { _, _ ->
                    SyncManager.rejectIncoming()
                }
                .setCancelable(false)
                .create()
        dialog.setOnDismissListener { if (incomingDialog === dialog) incomingDialog = null }
        dialog.show()
        incomingDialog = dialog
    }

    /** 确认框正文：批量发送时补一句"共 N 个，点接收就连续接收全部" */
    private fun buildIncomingMessage(offer: IncomingOffer, source: String, sizeText: String,
                                     isComic: Boolean, isMerge: Boolean): String {
        val ctx = context ?: return ""
        val base = when {
            isMerge -> ctx.getString(R.string.sync_comic_merge_message, source, sizeText)
            isComic -> ctx.getString(R.string.sync_comic_message, source, sizeText)
            else -> ctx.getString(R.string.sync_incoming_message,
                    source, offer.originName, sizeText)
        }
        if (offer.remaining <= 0) return base
        return base + ctx.getString(R.string.sync_incoming_batch_suffix, offer.remaining + 1)
    }

    private fun showDeviceSyncDialog() {
        val ctx = context ?: return
        SyncManager.init(ctx)

        val dialog = Dialog(ctx)
        val view = layoutInflater.inflate(R.layout.dialog_device_sync, null)
        val tvStatus = view.findViewById<TextView>(R.id.tv_sync_status)
        val searchHint = view.findViewById<TextView>(R.id.tv_sync_search_hint)
        val peerList = view.findViewById<LinearLayout>(R.id.ll_sync_peers)
        val peerScroll = view.findViewById<View>(R.id.sv_sync_peers)

        // 不再让用户手填 IP/端口/配对码：打开就搜索，发现自己的电脑直接连
        var host: String? = SyncManager.lastPeer()?.host
        var port: Int = SyncManager.lastPeer()?.port ?: SyncProtocol.TCP_PORT
        var autoTried = false
        var connected = false

        fun connectTo(targetHost: String, targetPort: Int) {
            host = targetHost
            port = targetPort
            searchHint.text = ctx.getString(R.string.sync_connecting_fmt, targetHost)
            SyncManager.connect(targetHost, targetPort, null)
        }

        tvStatus.text = SyncManager.status().value ?: ctx.getString(R.string.sync_status_idle)
        searchHint.text = ctx.getString(R.string.sync_searching)

        val peerObserver = Observer<List<DiscoveredPeer>> { peers ->
            peerList.removeAllViews()
            if (peers.isNullOrEmpty()) {
                peerScroll.visibility = View.GONE
                return@Observer
            }
            peerScroll.visibility = View.VISIBLE
            val pairedDevId = SyncManager.lastPeer()?.devId
            peers.forEach { peer ->
                val item = TextView(ctx)
                item.text = ctx.getString(R.string.sync_found_fmt, peer.name, peer.host, peer.port)
                item.textSize = 14f
                item.setTextColor(android.graphics.Color.BLACK)
                item.setPadding(8, 14, 8, 14)
                item.setOnClickListener { connectTo(peer.host, peer.port) }
                peerList.addView(item)
            }
            // 优先连"上次配对过的那台"，否则取第一台；一次面板只自动连一次，
            // 失败后可以点列表里的条目或按「重连」再试
            if (!autoTried && !connected) {
                val target = peers.firstOrNull { it.devId == pairedDevId } ?: peers.first()
                autoTried = true
                connectTo(target.host, target.port)
            }
        }
        SyncManager.discoveredPeers().observe(this, peerObserver)
        SyncManager.startDiscovery()

        // 首次配对才需要 6 位码：已配对时直接 AUTH，不需要用户输
        val stateObserver = Observer<SyncState> { state ->
            if (state == SyncState.AUTHENTICATED) {
                connected = true
            } else if (state == SyncState.NEED_PAIR && host != null) {
                promptPairCode(ctx, host!!, port)
            }
        }
        SyncManager.state().observe(this, stateObserver)

        view.findViewById<View>(R.id.btn_sync_search).setOnClickListener {
            autoTried = false
            connected = false
            searchHint.text = getString(R.string.sync_searching)
            SyncManager.stopDiscovery()
            SyncManager.startDiscovery()
        }
        view.findViewById<View>(R.id.btn_sync_connect).setOnClickListener {
            val h = host
            if (h == null) {
                Toast.makeText(ctx, R.string.sync_searching, Toast.LENGTH_SHORT).show()
                autoTried = false
                SyncManager.startDiscovery()
            } else {
                connectTo(h, port)
            }
        }
        view.findViewById<View>(R.id.btn_sync_close).setOnClickListener { dialog.dismiss() }
        view.findViewById<androidx.appcompat.widget.AppCompatButton>(R.id.btn_sync_connect)
                .text = getString(R.string.sync_reconnect)

        // 搜不到时给个明确提示，避免一直停在"正在搜索"
        val noPeerHint = Runnable {
            if (!connected && peerList.childCount == 0)
                searchHint.text = getString(R.string.sync_found_none)
        }
        view.postDelayed(noPeerHint, 5000)

        dialog.setContentView(view)
        dialog.setOnDismissListener {
            syncDialog = null
            view.removeCallbacks(noPeerHint)
            // 面板关掉就停止搜索，避免后台一直占着 UDP 端口
            SyncManager.stopDiscovery()
            SyncManager.discoveredPeers().removeObserver(peerObserver)
            SyncManager.state().removeObserver(stateObserver)
        }
        dialog.show()
        // Dialog 默认宽度按内容收缩，会把底部按钮挤到屏幕外；
        // 这里按屏幕宽度 92% 铺开（上限 480dp），保证两个按钮都在可视区
        val screenWidth = resources.displayMetrics.widthPixels
        val maxWidth = (480 * resources.displayMetrics.density).toInt()
        dialog.window?.setLayout(minOf((screenWidth * 0.92f).toInt(), maxWidth),
                ViewGroup.LayoutParams.WRAP_CONTENT)
        syncDialog = dialog
    }

    /** 只有首次配对（PC 上有 6 位配对码）才会弹这个输入框 */
    private fun promptPairCode(ctx: android.content.Context, host: String, port: Int) {
        // 和进入口令一致：6 个格子，输入了几位一眼可见
        val input = com.example.album.widget.PinBoxEditText(ctx)
        input.slots = 6
        val pad = (16 * resources.displayMetrics.density).toInt()
        val holder = android.widget.FrameLayout(ctx)
        holder.setPadding(pad, pad / 2, pad, 0)
        holder.addView(input, android.widget.FrameLayout.LayoutParams(
            android.view.ViewGroup.LayoutParams.MATCH_PARENT,
            (56 * resources.displayMetrics.density).toInt()
        ))
        AlertDialog.Builder(ctx)
                .setTitle(R.string.sync_pair_title)
                .setView(holder)
                .setPositiveButton(R.string.sync_connect) { _, _ ->
                    val code = input.digits
                    if (code.isNotEmpty())
                        SyncManager.connect(host, port, code)
                }
                .setNegativeButton(R.string.sync_close, null)
                .show()
    }

    override fun initView(root: View) {
        iv_add_image.setOnClickListener {
            if (mViewModel.pageFlag.value == mViewModel.videoFlag) {
                showVideoImportMenu()
            } else {
                mViewModel.loadFileList()
            }
        }
        iv_switch_display.setOnClickListener {
            mViewModel.switchDisplayMode()
        }
        iv_device_sync.setOnClickListener {
            showDeviceSyncDialog()
        }
        btn_del_encrypt_file.setOnClickListener{
            mViewModel.recycleSelectedFile()
        }
        btn_recover_encrypt_file.setOnClickListener{
            if(mViewModel.selectNumber.value!! > 0) {
                mViewModel.decode()
            } else {
                mViewModel.switchModel()
            }
        }
        btn_select_all_encrypt.setOnClickListener{
            mViewModel.selectAllEncryptFile()
        }
        btn_send_to_pc.setOnClickListener{
            sendSelectedFilesToPc()
        }
        // 移到最前：选中的按当前顺序排到第一位（不记录置顶状态）
        btn_pin.setOnClickListener{
            val changed = mViewModel.moveSelectedToFront()
            if (changed > 0) {
                Toast.makeText(context, getString(R.string.pin_top_done, changed),
                    Toast.LENGTH_SHORT).show()
            }
        }
        initRecycleView()
    }

    /** 视频页的“+”：可以继续走相册选视频，也可以从系统文件选择器导入音频 */
    private fun showVideoImportMenu() {
        val ctx = context ?: return
        AlertDialog.Builder(ctx)
                .setTitle("导入到视频")
                .setItems(arrayOf("从相册选择视频", "选择音频文件")) { _, which ->
                    if (which == 0) {
                        mViewModel.loadFileList()
                    } else {
                        pickAudioFiles()
                    }
                }
                .show()
    }

    private fun pickAudioFiles() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "audio/*"
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        startActivityForResult(intent, REQUEST_IMPORT_AUDIO)
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        if (requestCode == REQUEST_IMPORT_AUDIO) {
            if (resultCode == Activity.RESULT_OK) {
                val uris = ArrayList<Uri>()
                val clip = data?.clipData
                if (clip != null) {
                    for (i in 0 until clip.itemCount) {
                        clip.getItemAt(i)?.uri?.let { uris.add(it) }
                    }
                } else {
                    data?.data?.let { uris.add(it) }
                }
                if (uris.isNotEmpty()) {
                    mViewModel.importAudioUris(uris)
                } else {
                    Toast.makeText(context, "没有选择音频文件", Toast.LENGTH_SHORT).show()
                }
            }
            return
        }
        super.onActivityResult(requestCode, resultCode, data)
    }

    override fun initData(savedInstanceState: Bundle?) {
        super.initData(savedInstanceState)
        mViewModel.loadFileListResult.observe(this, Observer {
            if (it) {
                findNavController().navigate(R.id.galleryFragment)
                mViewModel.loadFileListResult.value = false
            }
        })
        mViewModel.pageModel.observe(this, Observer {
            imageAdapter?.notifyDataSetChanged()
            (activity as MainActivity).setBottomNavigationVisibility(it == mViewModel.viewModel)
        })
        mViewModel.displayMode.observe(this, Observer {
            applyDisplayMode()
        })
        // 切换图片/视频/文本页签时刷新布局：文本类型仅支持列表模式
        mViewModel.pageFlag.observe(this, Observer {
            applyDisplayMode()
        })
        initDeviceSync()
        mViewModel.selectAllEncryptResult.observe(this, Observer {
            if(it) {
                imageAdapter?.notifyDataSetChanged()
            }
        })
        // 选中项数量变化时刷新附件菜单/按钮状态即可（按钮文案固定"移到最前"）
        mViewModel.selectNumber.observe(this, Observer {
            btn_pin.text = getString(R.string.pin_top)
        })
        mViewModel.encryptResult.observe(this, Observer {

//            activity?.sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.parse("file://" + Environment.getExternalStorageDirectory())))
            if(it) {
                if(mViewModel.pageModel.value == 1) {
                    // 导出目标由 ViewModel 统一写 导出 目录并逐个扫描，这里只切回列表
                    mViewModel.switchModel()
                } else {
                    for(file in mViewModel.selectedFiles) {
                        activity?.sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(File((file.path)))))
                    }
                }

                mViewModel.resetSelectFile()
                (activity as MainActivity).hideLoadDialog()
            } else {
                (activity as MainActivity).showLoadDialog()
            }


            //scrollToPosition()
        })
        mViewModel.encrypt()
    }

    override fun setViewModel(binding: FragmentMainBinding, vm: MainViewModel) {
        binding.viewModel = vm
        binding.lifecycleOwner = this
    }

    /*override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        mViewModel = AlbumViewModel(requireActivity().application)
    }*/

    private var imageAdapter: PrivateImageAdapter? = null
    private lateinit var gridLayoutManager: GridLayoutManager
    private lateinit var listLayoutManager: LinearLayoutManager

    // 应用当前显示模式：文本类型强制列表模式，图片/视频跟随 displayMode
    private fun applyDisplayMode() {
        val isGrid = mViewModel.pageFlag.value != mViewModel.textFlag &&
                mViewModel.displayMode.value != mViewModel.displayList
        // 图标显示为可切换到的模式：网格下显示列表图标，列表下显示网格图标
        iv_switch_display.setImageResource(
                if (isGrid) R.drawable.ic_view_list_24 else R.drawable.ic_view_grid_24)
        rv_selected_image_list.layoutManager =
                if (isGrid) gridLayoutManager else listLayoutManager
        imageAdapter?.setViewMode(
                if (isGrid) PrivateImageAdapter.VIEW_TYPE_GRID else PrivateImageAdapter.VIEW_TYPE_LIST)
    }

    private fun initRecycleView() {
        gridLayoutManager = GridLayoutManager(context, SPAN_COUNT, GridLayoutManager.VERTICAL, false)
        gridLayoutManager.orientation = LinearLayoutManager.VERTICAL
        listLayoutManager = LinearLayoutManager(context, LinearLayoutManager.VERTICAL, false)

        // 初始 LayoutManager/适配器模式与 ViewModel 中的显示模式保持一致(文本类型强制列表)
        val isGrid = mViewModel.pageFlag.value != mViewModel.textFlag &&
                mViewModel.displayMode.value != mViewModel.displayList
        rv_selected_image_list.layoutManager = if (isGrid) gridLayoutManager else listLayoutManager
        imageAdapter = PrivateImageAdapter(mViewModel.encryptFiles, object: PrivateImageAdapter.OnClickListener{
            override fun show(privateFile: PrivateFile, position: Int) {
                when (privateFile.type) {
                    PrivateFileType.IMAGE.value -> showImage(privateFile, position)
                    PrivateFileType.VIDEO.value -> playVideo(privateFile, position)
                    // 锻炼视频用同一个播放器
                    PrivateFileType.WORKOUT.value -> playVideo(privateFile, position)
                    PrivateFileType.TEXT.value -> showText(privateFile, position)
                }
            }
        }, object: PrivateImageAdapter.OnCheckedChangeListener {
            override fun onCheckedChanged(file: PrivateFile, isChecked: Boolean) {
                mViewModel.checkPrivateFile(file, isChecked)
            }
        }, object: PrivateImageAdapter.OnLongClickListener {
            override fun enterEditModel(file: PrivateFile) {
                // 如果当前在查看模式长按进入编码模式, 已经是编辑模式长按无效
                if(mViewModel.pageModel.value == 0) {
                    mViewModel.switchModel()
                    //mViewModel.checkPrivateFile(file, true)
                }

            }
        })
        // 列表模式"更多"按钮：弹出底部菜单
        imageAdapter?.setOnMoreClickListener(object : PrivateImageAdapter.OnMoreClickListener {
            override fun onMoreClick(file: PrivateFile) {
                showFileMoreMenu(file)
            }
        })
        imageAdapter?.setViewMode(
                if (isGrid) PrivateImageAdapter.VIEW_TYPE_GRID else PrivateImageAdapter.VIEW_TYPE_LIST)
        rv_selected_image_list.adapter = imageAdapter

        // 拖拽排序（编辑模式下长按拖动；普通模式下长按仍是进入编辑）
        val touchCallback = object : ItemTouchHelper.SimpleCallback(
                ItemTouchHelper.UP or ItemTouchHelper.DOWN or
                        ItemTouchHelper.LEFT or ItemTouchHelper.RIGHT, 0) {
            override fun onMove(recyclerView: RecyclerView, viewHolder: RecyclerView.ViewHolder,
                                target: RecyclerView.ViewHolder): Boolean {
                val from = viewHolder.adapterPosition
                val to = target.adapterPosition
                if (from == RecyclerView.NO_POSITION || to == RecyclerView.NO_POSITION) return false
                imageAdapter?.moveItem(from, to)
                return true
            }

            override fun onSwiped(viewHolder: RecyclerView.ViewHolder, direction: Int) {}

            // 松手后把整份顺序存下来，切页签/重启都保持
            override fun clearView(recyclerView: RecyclerView, viewHolder: RecyclerView.ViewHolder) {
                super.clearView(recyclerView, viewHolder)
                imageAdapter?.let {
                    mViewModel.saveDisplayedOrder(mViewModel.currentPageType(), it.currentNames())
                }
            }

            // 只在编辑模式开启拖动，避免查看模式下滑动列表被误触
            override fun isLongPressDragEnabled(): Boolean =
                    mViewModel.pageModel.value == mViewModel.editModel
        }
        ItemTouchHelper(touchCallback).attachToRecyclerView(rv_selected_image_list)

        rv_selected_image_list.addOnScrollListener(object : RecyclerView.OnScrollListener() {
            override fun onScrollStateChanged(recyclerView: RecyclerView, newState: Int) {
                super.onScrollStateChanged(recyclerView, newState)
                if (recyclerView.layoutManager != null) {
                    getPositionAndOffset()
                }
            }
        })
    }

    fun getPositionAndOffset() {
        val layoutManager = rv_selected_image_list.layoutManager
        //获取可视的第一个view
        val topView = layoutManager?.getChildAt(0)
        if (topView != null) {
            //获取与该view的顶部的偏移量
            lastOffset = topView.top
            //得到该View的数组位置
            lastPosition = layoutManager.getPosition(topView)

        }
    }

    private fun scrollToPosition() {
        val layoutManager = rv_selected_image_list.layoutManager as LinearLayoutManager
        if(layoutManager != null && lastPosition > 0) {
            layoutManager.scrollToPositionWithOffset(lastPosition, lastOffset)
        }
    }

    fun showImage(image: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", image.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.imageFragment, bundle)
    }

    // 列表模式"更多"菜单：从屏幕下方弹出
    private fun showFileMoreMenu(file: PrivateFile) {
        activity?.let { act ->
            val dialog = Dialog(act, R.style.BottomMenuDialog)
            dialog.setContentView(R.layout.dialog_file_more)
            dialog.findViewById<TextView>(R.id.tv_menu_pin).text = getString(R.string.pin_top)
            dialog.findViewById<View>(R.id.ll_menu_pin).setOnClickListener {
                dialog.dismiss()
                mViewModel.moveFileToFront(file)
                Toast.makeText(context, getString(R.string.pin_top_done, 1),
                    Toast.LENGTH_SHORT).show()
            }
            dialog.findViewById<View>(R.id.ll_menu_rename).setOnClickListener {
                dialog.dismiss()
                showRenameDialog(file)
            }
            dialog.findViewById<View>(R.id.ll_menu_send_pc).setOnClickListener {
                dialog.dismiss()
                sendFileToPc(file)
            }
            dialog.show()
            dialog.window?.apply {
                setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                setGravity(Gravity.BOTTOM)
            }
        }
    }

    // 单文件同步到 PC：未连接时先引导用户去连，避免静默失败
    private fun sendFileToPc(file: PrivateFile) {
        val ctx = context ?: return
        SyncManager.init(ctx)
        if (!SyncManager.isAuthenticated()) {
            Toast.makeText(ctx, R.string.sync_need_connect, Toast.LENGTH_SHORT).show()
            showDeviceSyncDialog()
            return
        }
        val source = File(file.getFilePath())
        if (!source.exists()) {
            Toast.makeText(ctx, R.string.sync_file_missing, Toast.LENGTH_SHORT).show()
            return
        }
        Toast.makeText(ctx, R.string.sync_sending_wait, Toast.LENGTH_SHORT).show()
        SyncManager.sendFile(source, file.originName, syncTypeOf(file))
    }

    // 锻炼视频本地是 type=4，但协议里 4 是漫画包，所以发送时一律按普通视频(2)发
    private fun syncTypeOf(file: PrivateFile): Int =
            if (file.type == PrivateFileType.WORKOUT.value) SyncProtocol.TYPE_VIDEO else file.type

    // 多选模式：把勾选的图片/视频/文档串行发到 PC（协议同一时刻只能跑一个传输）
    private fun sendSelectedFilesToPc() {
        val ctx = context ?: return
        val selected = mViewModel.selectedPrivateFiles
        if (selected.isEmpty()) {
            Toast.makeText(ctx, R.string.sync_batch_none, Toast.LENGTH_SHORT).show()
            return
        }
        SyncManager.init(ctx)
        if (!SyncManager.isAuthenticated()) {
            Toast.makeText(ctx, R.string.sync_need_connect, Toast.LENGTH_SHORT).show()
            showDeviceSyncDialog()
            return
        }
        val tasks = ArrayList<SyncManager.SendTask>()
        for (file in selected) {
            val source = File(file.getFilePath())
            if (!source.exists()) continue   // 已被移走/删除的直接跳过，不打断整批
            tasks.add(SyncManager.SendTask(source, file.originName, syncTypeOf(file)))
        }
        if (tasks.isEmpty()) {
            Toast.makeText(ctx, R.string.sync_file_missing, Toast.LENGTH_SHORT).show()
            return
        }
        Toast.makeText(ctx, getString(R.string.sync_sending_batch, tasks.size),
                Toast.LENGTH_SHORT).show()
        SyncManager.sendFiles(tasks)
    }

    // 重命名对话框：屏幕中间显示多行输入框，底部取消/确认按钮
    private fun showRenameDialog(file: PrivateFile) {
        activity?.let { act ->
            val dialog = Dialog(act, R.style.RenameDialog)
            dialog.setContentView(R.layout.dialog_rename)
            val editText = dialog.findViewById<AppCompatEditText>(R.id.et_rename)
            // 输入框只放"基名"，后缀（.mp4/.jpg/...）留在库里不显示；
            // 确认时再自动拼回去，避免改名把扩展名弄丢
            val fullName = file.originName
            val dot = fullName.lastIndexOf('.')
            val baseName = if (dot > 0) fullName.substring(0, dot) else fullName
            val suffix = if (dot > 0) fullName.substring(dot) else ""
            editText.setText(baseName)
            dialog.findViewById<View>(R.id.btn_rename_cancel).setOnClickListener {
                dialog.dismiss()
            }
            dialog.findViewById<View>(R.id.btn_rename_confirm).setOnClickListener {
                val input = editText.text.toString().trim()
                if (input.isEmpty()) {
                    Toast.makeText(act, R.string.tip_rename_empty, Toast.LENGTH_SHORT).show()
                    return@setOnClickListener
                }
                val newName = if (suffix.isNotEmpty() && !input.endsWith(suffix))
                    input + suffix else input
                dialog.dismiss()
                mViewModel.renameFile(file, newName)
            }
            dialog.show()
            dialog.window?.setLayout(
                    (act.resources.displayMetrics.widthPixels * 0.85f).toInt(),
                    ViewGroup.LayoutParams.WRAP_CONTENT)
            // 打开即全选，直接打字就能覆盖原名
            editText.requestFocus()
            editText.selectAll()
        }
    }

    fun playVideo(video: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", video.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.videoActivity, bundle)
    }

    fun showText(text: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", text.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.textActivity, bundle)
    }

    override fun onDestroyView() {
        SyncManager.sendResultListener = null
        incomingDialog?.dismiss()
        incomingDialog = null
        mViewModel.loadFileListResult.removeObservers(this);
        super.onDestroyView()
    }

    companion object {
        const val SPAN_COUNT = 4
        private const val REQUEST_IMPORT_AUDIO = 1002
    }
}