package com.example.viewmodel

import android.app.Application
import com.example.viewmodel.base.BaseViewModel
import com.example.model.bean.PrivateFileType
import com.lipeng.utils.CommonUtil
import java.io.File

class SplashViewModel(application: Application): BaseViewModel(application) {
    init {
        // 先搬旧版根目录的 image/video/text/comic/workout 到 导入/，再创建新目录
        CommonUtil.migratePrivateDirectoriesToImport()

        val exportDir = File(CommonUtil.getExportDirectory())
        if (!exportDir.exists()) {
            exportDir.mkdirs()
        }
        CommonUtil.getExportDirectories().forEach { path ->
            val moduleDir = File(path)
            if (!moduleDir.exists()) moduleDir.mkdirs()
        }
        for (type in listOf(
            PrivateFileType.IMAGE,
            PrivateFileType.VIDEO,
            PrivateFileType.TEXT,
            PrivateFileType.WORKOUT
        )) {
            val dir = File(CommonUtil.getPrivateDirectoryByType(type.value))
            if (!dir.exists()) dir.mkdirs()
        }
        val comicDir = File(CommonUtil.getComicPrivateDirectory())
        if (!comicDir.exists()) comicDir.mkdirs()
    }
}