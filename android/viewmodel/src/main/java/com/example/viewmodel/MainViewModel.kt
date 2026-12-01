package com.example.viewmodel

import android.app.Application
import android.content.ContentResolver
import android.media.MediaScannerConnection
import android.net.Uri
import android.os.Environment
import android.provider.MediaStore
import android.provider.OpenableColumns
import android.util.Log
import android.webkit.MimeTypeMap
import androidx.databinding.ObservableArrayList
import androidx.lifecycle.MutableLiveData
import androidx.lifecycle.Observer
import com.example.model.bean.*
import com.example.model.database.DatabaseManager
import com.example.viewmodel.base.BaseViewModel
import com.example.viewmodel.utils.FileUtils
import com.lipeng.utils.CommonUtil
import io.reactivex.Flowable
import io.reactivex.android.schedulers.AndroidSchedulers
import io.reactivex.schedulers.Schedulers
import java.io.File
import java.lang.Exception
import java.util.HashSet

typealias MyFile = com.example.model.bean.File

class MainViewModel: BaseViewModel() {
    // ***********************常量***********************
    val imageFlag = PrivateFileType.IMAGE.value
    val videoFlag = PrivateFileType.VIDEO.value
    val textFlag = PrivateFileType.TEXT.value
    // 锻炼视频：导入来源同样是系统相册里的视频，只是加密后落到 workout 目录
    val workoutFlag = PrivateFileType.WORKOUT.value

    val viewModel = 0
    val editModel = 1

    // 显示模式：网格(当前默认)/列表
    val displayGrid = 0
    val displayList = 1
    var displayMode = MutableLiveData<Int>().apply { value = displayGrid }

    var pageFlag = MutableLiveData<Int>()

    var result = MutableLiveData<String>()

    var tempFolders = ArrayList<Folder>()



    var initialled = MutableLiveData<Boolean>()

    private var totalFolderId = 0

    var selectedFiles = ArrayList<MyFile>()
    var selectedPrivateFiles = ArrayList<PrivateFile>()
    var encryptFiles = ObservableArrayList<PrivateFile>()

    var selectNumber = MutableLiveData<Int>()

    var selectInfo = MutableLiveData<String>()

    var encryptResult = MutableLiveData<Boolean>()

    var folders = ObservableArrayList<Folder>()
    var files = ObservableArrayList<MyFile>()
    var allFiles = ArrayList<MyFile>()

    var currentFolder = MutableLiveData<Folder>()
    var loadFileListResult = MutableLiveData<Boolean>()

    var pageModel = MutableLiveData<Int>()

    var selectAllResult = MutableLiveData<Boolean>()
    var selectAllEncryptResult = MutableLiveData<Boolean>()

/*    constructor(mApplication: Application):super(mApplication) {
        //getImageList()
    }*/

    fun initial(application: Application): MainViewModel {
        mApplication = application
        pageModel.value = viewModel
        pageFlag.value = imageFlag
        selectNumber.value = 0
        selectInfo.value = "退出"
        encryptResult.value = true
        selectAllResult.value = false
        selectAllEncryptResult.value = false
        updateEncryptFile(true)
        return this
    }

    fun switchModel() {
        if(pageModel.value == viewModel) pageModel.value = editModel else pageModel.value = viewModel
    }

    // 切换网格/列表显示模式
    fun switchDisplayMode() {
        displayMode.value = if (displayMode.value == displayGrid) displayList else displayGrid
    }

    fun reloadPageInfo() {
        Log.e("MainViewModel", pageFlag.value?.toString())
        pageFlag.value?.let {
            encryptFiles.clear()
            updateEncryptFile()
        }
    }

    fun deleteAllFile() {
        if (encryptFiles.isEmpty()) {
            return
        }
        encryptResult.value = false
        Flowable.just(encryptFiles).flatMap {
            for (myFile in it) {
                FileUtils.deleteFile(myFile.originPath)
                DatabaseManager.dbManager.getPrivateFileDao().remove(myFile)
            }
            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            loadRecycleFile()
            resetSelectFile()
            encryptResult.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }
    // 回收站删除文件
    fun deleteSelectedFile() {
        if (selectedPrivateFiles.isEmpty()) {
            return
        }
        encryptResult.value = false
        Flowable.just(selectedPrivateFiles).flatMap {
            for (myFile in it) {
                FileUtils.deleteFile(myFile.originPath)
                DatabaseManager.dbManager.getPrivateFileDao().remove(myFile)
            }
            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            loadRecycleFile()
            resetSelectFile()
            encryptResult.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }
    // 回收站恢复文件
    fun recoverSelectedFile() {
        if (selectedPrivateFiles.isEmpty()) {
            return
        }
        encryptResult.value = false
        Flowable.just(selectedPrivateFiles).flatMap {
            for (myFile in it) {
                myFile.status = PrivateFileStatus.Valid.value
                DatabaseManager.dbManager.getPrivateFileDao().update(myFile)
            }
            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            loadRecycleFile()
            resetSelectFile()
            encryptResult.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }

    fun recycleSelectedFile() {
        if (selectedPrivateFiles.isEmpty()) {
            return
        }
        encryptResult.value = false
        Flowable.just(selectedPrivateFiles).flatMap {
            for (myFile in it) {
                myFile.status = PrivateFileStatus.Invalid.value
                DatabaseManager.dbManager.getPrivateFileDao().update(myFile)
            }
            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            updateEncryptFile()
            resetSelectFile()
            encryptResult.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }

    fun loadFileList() {
        if (Environment.getExternalStorageState() != Environment.MEDIA_MOUNTED) {
            //Toast.makeText(context, "当前存储卡不可用", Toast.LENGTH_SHORT).show()
            result.value = "当前存储卡不可用"
            return
        }

        mDisPosable.add(Flowable.just(1).flatMap {
            try {
                allFiles.clear()
                tempFolders.clear()
                scanFiles()
            } catch (e: Exception) {
                throw Throwable(e.message)
            }

            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            files.clear()
            folders.clear()

            currentFolder.value = tempFolders[0]
            files.addAll(allFiles)
            folders.addAll(tempFolders)
            result.value = ""
            loadFileListResult.value = true
        }, {
            result.value = "文件加载失败!"
            Log.e("MainViewModel","loadFileList failed! Error: " + it.message)
        }))
    }

    private fun getPageFlag(): Int {
        var flag = imageFlag
        pageFlag.value?.let{
            flag = it
        }
        return flag;
    }

    private fun getCurrentFileType(): Int {
        return getPageFlag()
    }

    private fun getCurrentFileStatus(): Int {
        return PrivateFileStatus.Valid.value
    }

    private fun getCurrentPageFiles() :List<PrivateFile> {
        val type = getPageFlag()
        val status = PrivateFileStatus.Valid.value
        return DatabaseManager.dbManager.getPrivateFileDao().getFiles(type, status)
    }

    private fun getRecycleFiles() :List<PrivateFile> {
        val type = getPageFlag()
        val status = PrivateFileStatus.Invalid.value
        return DatabaseManager.dbManager.getPrivateFileDao().getFiles(type, status)
    }

    // 判断新查出的列表与当前列表是否一致(id+status)，一致则无需刷新，避免返回预览模式时列表闪烁
    private fun isSameFileList(list: List<PrivateFile>): Boolean {
        if (encryptFiles.size != list.size) {
            return false
        }
        for (i in list.indices) {
            if (encryptFiles[i].id != list[i].id || encryptFiles[i].status != list[i].status) {
                return false
            }
        }
        return true
    }

    private fun updateEncryptFile(isInit: Boolean = false) {
        Flowable.just(1).flatMap {
            var list = getCurrentPageFiles()
            // 置顶优先：本机记住的顺序排最前，其余保持数据库原顺序
            list = applyPinOrder(getPageFlag(), list)
            return@flatMap Flowable.just(list)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            if (!isSameFileList(it)) {
                encryptFiles.clear()
                for (privateFile in it) {
                    // 重新查出来的对象丢了勾选态，按 id 还原，避免置顶后多选框全被清空
                    privateFile.selected = selectedPrivateFiles.any { s -> s.id == privateFile.id }
                    encryptFiles.add(privateFile)
                }
            }
            if(isInit)
                initialled.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }

    // ---------------------------------------------------------------- 手动顺序排序

    /** 用户手动排的顺序存本机设置：每个模块一份，值是加密文件名（PrivateFile.name） */
    private fun orderPrefs() =
        mApplication!!.getSharedPreferences("module_order", android.content.Context.MODE_PRIVATE)

    /** 读出当前模块的手动顺序；列表里命中它的排前面，新导入的（不在表里）保持原顺序排后面 */
    private fun pinOrderOf(type: Int): List<String> {
        val raw = orderPrefs().getString(keyOf(type), "") ?: ""
        return if (raw.isBlank()) emptyList() else raw.split("\n").filter { it.isNotBlank() }
    }

    private fun savePinOrder(type: Int, list: List<String>) {
        orderPrefs().edit().putString(keyOf(type), list.joinToString("\n")).apply()
    }

    private fun keyOf(type: Int) = "pin_$type"

    private fun applyPinOrder(type: Int, list: List<PrivateFile>): List<PrivateFile> {
        val pins = pinOrderOf(type)
        if (pins.isEmpty() || list.size < 2) return list
        val indexOf = HashMap<String, Int>()
        pins.forEachIndexed { index, name -> indexOf[name] = index }
        val pinned = ArrayList<Pair<Int, PrivateFile>>()
        val rest = ArrayList<PrivateFile>()
        for (file in list) {
            val index = indexOf[file.name]
            if (index == null) rest.add(file) else pinned.add(Pair(index, file))
        }
        if (pinned.isEmpty()) return list
        pinned.sortBy { it.first }
        val out = ArrayList<PrivateFile>(list.size)
        pinned.forEach { out.add(it.second) }
        out.addAll(rest)
        return out
    }

    /**
     * 把当前选中的私密文件排到第一位（按当前列表从上到下）。
     * 只调整顺序，不再记录“置顶”状态，所以没有取消操作。
     * 返回受影响的条数，0 表示没有可操作的文件。
     */
    fun moveSelectedToFront(): Int {
        if (selectedPrivateFiles.isEmpty()) return 0
        val type = getPageFlag()
        val names = encryptFiles
            .filter { file -> selectedPrivateFiles.any { it.id == file.id } }
            .map { it.name }
        val changed = moveNamesToFront(type, names)
        if (changed > 0) updateEncryptFile()
        return changed
    }

    /** 单个文件排到第一位（列表条目底部菜单用） */
    fun moveFileToFront(file: PrivateFile): Boolean {
        val changed = moveNamesToFront(file.type, listOf(file.name))
        if (changed > 0) updateEncryptFile()
        return changed > 0
    }

    private fun moveNamesToFront(type: Int, names: List<String>): Int {
        if (names.isEmpty()) return 0
        val order = pinOrderOf(type).toMutableList()
        order.removeAll(names)
        order.addAll(0, names)
        savePinOrder(type, order)
        return names.size
    }

    /**
     * 拖拽排序落盘：把适配器当前的完整顺序（name 列表）存成该模块的顺序表。
     * 顺序表里存全量，所以下次刷新、切页签回来顺序都不变。
     */
    fun saveDisplayedOrder(type: Int, names: List<String>) {
        if (names.isEmpty()) return
        savePinOrder(type, names)
    }

    fun currentPageType(): Int = getPageFlag()

    /** 跨端同步接收完成后刷新当前列表 */
    fun refreshPrivateFiles() {
        updateEncryptFile()
    }

    fun loadRecycleFile() {
        Flowable.just(1).flatMap {
            var list = getRecycleFiles()
            return@flatMap Flowable.just(list)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            if (!isSameFileList(it)) {
                encryptFiles.clear()
                for (privateFile in it) {
                    encryptFiles.add(privateFile)
                }
            }
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }

    fun resetSelectFile() {
        for (sFile in selectedPrivateFiles) {
            sFile.selected = false
        }
        selectedPrivateFiles.clear()
        selectedFiles.clear()
        selectNumber.value = 0
        selectInfo.value = "退出"
    }

    fun decode() {
        if (selectedPrivateFiles.isEmpty()) {
            return
        }
        encryptResult.value = false
        Flowable.just(selectedPrivateFiles).flatMap { files ->
            val exportBase = CommonUtil.getExportDirectory()
            val exported = ArrayList<PrivateFile>()
            val exportedPaths = ArrayList<String>()
            var failed = 0
            for (privateFile in files) {
                val exportDir = File(CommonUtil.getExportDirectoryByType(privateFile.type))
                if (!exportDir.exists() && !exportDir.mkdirs()) {
                    Log.e("MainViewModel", "create export dir failed")
                    failed++
                    continue
                }
                val source = File(privateFile.getFilePath())
                if (!source.exists()) {
                    Log.i("MainViewModel", "export source missing")
                    failed++
                    continue
                }
                val target = uniqueExportFile(exportDir, privateFile.originName)
                if (FileUtils.renameFile(source.absolutePath, target.absolutePath)) {
                    exported.add(privateFile)
                    exportedPaths.add(target.absolutePath)
                } else {
                    Log.i("MainViewModel", "export file failure")
                    failed++
                }
            }

            // 只删除真正导出成功的记录，失败的文件仍留在私密目录里可重试
            if (exported.isNotEmpty()) {
                DatabaseManager.dbManager.getPrivateFileDao().remove(exported)
            }
            if (exportedPaths.isNotEmpty()) {
                mApplication?.let {
                    MediaScannerConnection.scanFile(it, exportedPaths.toTypedArray(), null, null)
                }
            }
            result.postValue(when {
                exported.isNotEmpty() && failed > 0 -> "已导出 ${exported.size} 个，$failed 个失败"
                exported.isNotEmpty() -> "已导出 ${exported.size} 个到 $exportBase（按模块分目录）"
                else -> "没有可导出的文件"
            })
            Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            updateEncryptFile()
            encryptResult.value = true
        },{
            encryptResult.value = true
            result.value = "导出失败"
            Log.e("MainViewModel", "export error", it)
        })
    }

    /** 导出目录内重名时自动加 (1)/(2)，绝不覆盖已有明文文件 */
    private fun uniqueExportFile(dir: File, originName: String): File {
        var name = File(originName).name.trim()
        if (name.isEmpty()) name = "导出文件"
        var candidate = File(dir, name)
        if (!candidate.exists()) return candidate

        val dot = name.lastIndexOf('.')
        val stem = if (dot > 0) name.substring(0, dot) else name
        val ext = if (dot > 0) name.substring(dot) else ""
        for (i in 1 until 1000) {
            candidate = File(dir, "$stem ($i)$ext")
            if (!candidate.exists()) return candidate
        }
        return File(dir, "$stem (${System.currentTimeMillis()})$ext")
    }

    fun encrypt() {
        if (selectedFiles.isEmpty()) {
            updateEncryptFile()
            return
        }
        encryptResult.value = false
        Flowable.just(selectedFiles).flatMap {
            var encryptList = ArrayList<PrivateFile>()
            val type = getCurrentFileType()
            for (myFile in it) {
                var privateFilename = FileUtils.getPrivateFileName(type, myFile.name)
                var privateFilePath = FileUtils.getPrivateDirectory(type) + privateFilename
                var privateFile = PrivateFile(0, privateFilename, type, getCurrentFileStatus(), myFile.name, myFile.path, false)
                if(FileUtils.renameFile(myFile.path , privateFilePath)) {
                    encryptList.add(privateFile)
                } else {
                    Log.i("MainViewModel", "move file failure!")
                }
            }
            DatabaseManager.dbManager.getPrivateFileDao().insert(encryptList)
            return@flatMap Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            updateEncryptFile()
            //resetSelectFile()
            encryptResult.value = true
        },{
            Log.e("MainViewModel", "encrypt insert failed", it)
        })
    }

    /**
     * 从系统文件选择器导入音频。
     * 音频在数据层归入视频类型（type=2）：落在 video 目录、改名 .video.private，
     * 这样列表、加密、回收站、跨端发送/接收全部复用现成的视频链路。
     */
    fun importAudioUris(uris: List<Uri>) {
        if (uris.isEmpty()) {
            return
        }
        encryptResult.value = false
        var imported = 0
        var failed = 0
        mDisPosable.add(Flowable.just(uris).flatMap { list ->
            val records = ArrayList<PrivateFile>()
            for (uri in list) {
                try {
                    val originName = resolveAudioName(uri)
                    if (originName == null || !CommonUtil.isAudioFile(originName)) {
                        failed++
                        continue
                    }
                    val blobName = FileUtils.getPrivateFileName(videoFlag, originName)
                    val targetDir = File(CommonUtil.getVideoPrivateDirectory())
                    if (!targetDir.exists() && !targetDir.mkdirs()) {
                        failed++
                        continue
                    }
                    val target = File(targetDir, blobName)
                    val temp = File(targetDir, "$blobName.part")
                    val input = mApplication!!.contentResolver.openInputStream(uri)
                    if (input == null) {
                        failed++
                        continue
                    }
                    input.use { source ->
                        temp.outputStream().use { output -> source.copyTo(output) }
                    }
                    if (!FileUtils.renameFile(temp.absolutePath, target.absolutePath)) {
                        temp.delete()
                        failed++
                        continue
                    }
                    records.add(PrivateFile(
                            0,
                            blobName,
                            videoFlag,
                            PrivateFileStatus.Valid.value,
                            originName,
                            CommonUtil.getPrivateDirectory() + originName,
                            false
                    ))
                } catch (e: Exception) {
                    failed++
                    Log.e("MainViewModel", "import audio failed", e)
                }
            }
            if (records.isNotEmpty()) {
                DatabaseManager.dbManager.getPrivateFileDao().insert(records)
            }
            imported = records.size
            Flowable.just(1)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            updateEncryptFile()
            encryptResult.value = true
            result.value = when {
                imported > 0 && failed > 0 -> "已导入 $imported 个音频，$failed 个失败"
                imported > 0 -> "已导入 $imported 个音频"
                else -> "没有可导入的音频文件"
            }
        }, {
            encryptResult.value = true
            result.value = "导入音频失败"
            Log.e("MainViewModel", "import audio error", it)
        }))
    }

    /** 从 content Uri 取显示名；没有扩展名时用 MIME 补一个，保证原文件名可还原 */
    private fun resolveAudioName(uri: Uri): String? {
        val resolver = mApplication?.contentResolver ?: return null
        var name: String? = null
        resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            if (cursor.moveToFirst()) {
                val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (index >= 0) name = cursor.getString(index)
            }
        }
        name = name?.let { File(it).name }?.trim()
        if (name.isNullOrEmpty()) {
            return null
        }
        if (CommonUtil.isAudioFile(name!!)) {
            return name
        }
        val ext = MimeTypeMap.getSingleton()
                .getExtensionFromMimeType(resolver.getType(uri))
        if (ext.isNullOrEmpty()) {
            return name
        }
        val dot = name!!.lastIndexOf('.')
        return if (dot > 0) name!!.substring(0, dot) + "." + ext else "$name.$ext"
    }

    // 重命名加密文件：仅修改原始名称(显示名称)，不修改加密文件名和存储路径
    fun renameFile(file: PrivateFile, newName: String) {
        Flowable.just(file).flatMap {
            // 生成仅 originName 不同的新记录，通过主键 id 更新数据库 origin_name 字段
            val newFile = PrivateFile(it.id, it.name, it.type, it.status, newName, it.originPath, it.selected)
            DatabaseManager.dbManager.getPrivateFileDao().update(newFile)
            return@flatMap Flowable.just(newFile)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            // 替换列表对应元素，触发 onItemRangeChanged 回调刷新列表 UI
            val index = encryptFiles.indexOfFirst { f -> f.id == it.id }
            if (index >= 0) {
                encryptFiles[index] = it
            }
        },{
            Log.e("MainViewModel", "renameFile failed", it)
        })
    }

    fun checkPrivateFile(file: PrivateFile, isChecked: Boolean) {
        try {
            file.selected = isChecked
            if (isChecked) {
                selectedPrivateFiles.add(file)
            } else {
                for (sFile in selectedPrivateFiles) {
                    if (sFile.name == file.name) {
                        selectedPrivateFiles.remove(sFile)
                        break
                    }
                }
            }

            selectNumber.value = selectedPrivateFiles.size

            if (selectedPrivateFiles.size == 0) {
                selectInfo.value = "退出"
            } else {
                selectInfo.value = "导出(" + selectedPrivateFiles.size + ")"
            }
        } catch (e:Exception) {
            Log.e("MainViewModel", "checkPrivateFile Error:" + e.message)
        }
    }

    fun selectAllFile() {
        selectAllResult.value = false
        if(selectedFiles.isNotEmpty()) {
            for (sFile in selectedFiles) {
                sFile.selected = false

                if (currentFolder.value!!.id != totalFolderId) {
                    for (myFile in allFiles) {
                        if (myFile.path == sFile.path) {
                            myFile.selected = false
                        }
                    }
                }
            }

            selectedFiles.clear()
        } else {
            for (sFile in files) {
                sFile.selected = true
                selectedFiles.add(sFile)

                if (currentFolder.value!!.id != totalFolderId) {
                    for (myFile in allFiles) {
                        if (myFile.path == sFile.path) {
                            myFile.selected = true
                        }
                    }
                }
            }
        }

        selectNumber.value = selectedFiles.size

        if (selectedFiles.size == 0) {
            selectInfo.value = "退出"
        } else {
            selectInfo.value = "确定(" + selectedFiles.size + ")"
        }
        selectAllResult.value = true
    }

    fun selectAllEncryptFile() {
        selectAllEncryptResult.value = false
        if(selectedPrivateFiles.isNotEmpty()) {
            for (sFile in selectedPrivateFiles) {
                sFile.selected = false
            }
            selectedPrivateFiles.clear()
        } else {
            for (sFile in encryptFiles) {
                sFile.selected = true
                selectedPrivateFiles.add(sFile)
            }
        }

        selectNumber.value = selectedPrivateFiles.size

        if (selectedPrivateFiles.size == 0) {
            selectInfo.value = "退出"
        } else {
            selectInfo.value = "导出(" + selectedPrivateFiles.size + ")"
        }
        selectAllEncryptResult.value = true
    }

    fun checkFile(file: MyFile, isChecked: Boolean) {
        try {
            file.selected = isChecked
            if (isChecked) {
                selectedFiles.add(file)
            } else {
                for (sFile in selectedFiles) {
                    if (sFile.path == file.path) {
                        selectedFiles.remove(sFile)
                        break
                    }
                }
            }

            if (currentFolder.value!!.id != totalFolderId) {
                for (myFile in allFiles) {
                    if (myFile.path == file.path) {
                        myFile.selected = isChecked
                    }
                }
            }

            selectNumber.value = selectedFiles.size

            if (selectedFiles.size == 0) {
                selectInfo.value = "退出"
            } else {
                selectInfo.value = "确定(" + selectedFiles.size + ")"
            }
        } catch (e:Exception) {
            Log.e("MainViewModel", "checkFile Error:" + e.message)
        }

    }

    private fun getFileSelectStatus(path: String): Boolean {
        for (file in selectedFiles) {
            if (file.path == path)
                return true
        }
        return false
    }

    private val uriMap = mapOf(imageFlag to MediaStore.Images.Media.EXTERNAL_CONTENT_URI, videoFlag to MediaStore.Video.Media.EXTERNAL_CONTENT_URI, textFlag to MediaStore.Files.getContentUri("external"), workoutFlag to MediaStore.Video.Media.EXTERNAL_CONTENT_URI)
    private val orderMap = mapOf(imageFlag to MediaStore.Images.Media.DATE_MODIFIED, videoFlag to MediaStore.Video.Media.DATE_MODIFIED, textFlag to MediaStore.Files.FileColumns.DATE_MODIFIED, workoutFlag to MediaStore.Video.Media.DATE_MODIFIED)
    private val dataColumnMap = mapOf(imageFlag to MediaStore.Images.Media.DATA, videoFlag to MediaStore.Video.Media.DATA, textFlag to MediaStore.Files.FileColumns.DATA, workoutFlag to MediaStore.Video.Media.DATA)

    private fun getCurrentUri(): Uri {
        return uriMap.getOrElse(getPageFlag(), { MediaStore.Images.Media.EXTERNAL_CONTENT_URI });
    }

    private fun getCurrentOrder(): String {
        return orderMap.getOrElse(getPageFlag(), { MediaStore.Images.Media.TITLE })
    }

    private fun getCurrentMediaData(): String {
        return dataColumnMap.getOrElse(getPageFlag(), {MediaStore.Images.Media.DATA})
    }

    // 组装 MediaStore 查询条件：文本类型按 MIME 过滤文本/pdf 文件，md 额外按扩展名兜底(部分 ROM 不识别 markdown MIME)
    private fun getCurrentSelection(dir: String?): Pair<String?, Array<String>?> {
        val mimeSelection = "(" + MediaStore.Files.FileColumns.MIME_TYPE + " like ? or " +
                MediaStore.Files.FileColumns.MIME_TYPE + " = ? or " +
                MediaStore.Files.FileColumns.DISPLAY_NAME + " like ?)"
        val mimeArgs = arrayOf("text/%", "application/pdf", "%.md")
        return when {
            getPageFlag() != textFlag && dir == null -> null to null
            getPageFlag() != textFlag -> "${getCurrentMediaData()} like ?" to arrayOf("$dir%")
            dir == null -> mimeSelection to mimeArgs
            else -> "${getCurrentMediaData()} like ? and $mimeSelection" to arrayOf("$dir%") + mimeArgs
        }
    }

    fun selectFolder(folder: Folder) {
        if (folder.id == currentFolder.value!!.id) return
        currentFolder.value!!.selected = false
        folder.selected = true
        if (totalFolderId == folder.id) {
            currentFolder.value = folder
            files.clear()
            files.addAll(allFiles)
            return
        }
        var flag = getPageFlag()
        val mediaUri = getCurrentUri()
        val sortOrder = getCurrentOrder()
        var column = getCurrentMediaData()
        var tempFiles = ArrayList<MyFile>()
        mDisPosable.add(Flowable.just(folder).flatMap { it ->
            val (selection, selectionArgs) = getCurrentSelection(it.dir)
            mApplication!!.contentResolver.query(
                    mediaUri,
                null,
                    selection,
                selectionArgs,
                    sortOrder
            )?.let{cursor->
                val count = cursor!!.count
                for (i in count - 1 downTo 0) {
                    cursor.moveToPosition(i)
                    val path = cursor.getString(cursor.getColumnIndex(column))
                    tempFiles.add(MyFile(File(path).name, path, getFileSelectStatus(path)))
                }
                cursor.close()
            }
            return@flatMap Flowable.just(true)
        }.subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread()).subscribe({
            currentFolder.value = folder
            files.clear()
            files.addAll(tempFiles)
        }, {
            result.value = "打开文件目录失败!"
            Log.e("MainViewModel","selectFolder failed! Error: " + it.message)
        }))

    }

    private fun scanFiles() {
        var flag = getPageFlag()
        val mediaUri = getCurrentUri()
        val sortOrder = getCurrentOrder()
        val (selection, selectionArgs) = getCurrentSelection(null)
        val cr: ContentResolver = mApplication!!.contentResolver
        val cursor = cr.query(
                mediaUri,
            null,
            selection,
            selectionArgs,
            sortOrder
        )
        var folderId = 0
        val dirPaths: MutableSet<String> = HashSet()
        val count = cursor!!.count
        var column = getCurrentMediaData()
        for (i in count - 1 downTo 0) {
            cursor.moveToPosition(i)
            val path = cursor.getString(cursor.getColumnIndex(column))
            if (i == count - 1) {
                val folderName = when (flag) {
                    imageFlag -> "所有图片"
                    videoFlag -> "所有视频"
                    workoutFlag -> "所有视频"
                    else -> "所有文本"
                }
                val folder = Folder(folderId, "",path, folderName, count,true,0)
                totalFolderId = folder.id
                tempFolders.add(folder)
                folderId += 1
            }
            val fileBean = MyFile(File(path).name, path, false)
            allFiles.add(fileBean)
            val parentFile = File(path).parentFile ?: continue
            val dirPath = parentFile.absolutePath
            if (dirPaths.contains(dirPath)) {
                continue
            } else {
                dirPaths.add(dirPath)
                var folder = Folder(folderId, dirPath, path, parentFile.name, 0, false, 1)
                if (parentFile.name == "0") {
                    // parentFile.name为"0"代表外存储根目录
                    // TODO: 还需要测试下插sd卡的手机, sd卡中图片的根目录是多少
                    folder.dirName = "外部存储"
                }
                tempFolders.add(folder)
                folderId += 1

                val (dirSelection, dirSelectionArgs) = getCurrentSelection(dirPath)
                cr.query(
                        mediaUri,
                    null,
                        dirSelection,
                    dirSelectionArgs,
                        sortOrder
                )?.count?.let{
                    folder.size = it
                }
            }
        }
        cursor.close()
    }

    inner class NullAlbumDirectoryException(message: String): Exception(message)

    companion object {
        private var instance = MainViewModel()
        fun getInstance() = instance
    }
}