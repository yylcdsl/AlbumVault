package com.lipeng.utils

import android.os.Environment
import java.io.File

class CommonUtil {
    companion object {
        private val privateDirectory = Environment.getExternalStorageDirectory().absolutePath + "/PrivateAlbum/"
        // 所有私密文件下沉到 导入/，导出继续放在 导出/，两者同级
        private val importDirectory = privateDirectory + "导入/"
        // 统一出口目录：解密导出的文件固定放这里，不再让用户逐次选择目录
        private val exportDirectory = privateDirectory + "导出/"
        private val exportImageDirectory = exportDirectory + "图片/"
        private val exportVideoDirectory = exportDirectory + "视频/"
        private val exportTextDirectory = exportDirectory + "文档/"
        private val exportWorkoutDirectory = exportDirectory + "锻炼/"
        private val exportComicDirectory = exportDirectory + "漫画/"
        private val imagePrivateDirectory = importDirectory + "image/"
        private val videoPrivateDirectory = importDirectory + "video/"
        private val textPrivateDirectory = importDirectory + "text/"
        private val comicPrivateDirectory = importDirectory + "comic/"
        // 锻炼视频单独一个目录，避免和普通视频混在一起
        private val workoutPrivateDirectory = importDirectory + "workout/"

        // 文件类型常量，与 model 模块的 PrivateFileType 保持一致
        private const val TYPE_IMAGE = 1
        private const val TYPE_VIDEO = 2
        private const val TYPE_TEXT = 3
        private const val TYPE_WORKOUT = 4

        // Android MediaPlayer 原生可播的音频格式；与视频一样归入 type=2
        private val audioExtensions = setOf(
            "mp3", "m4a", "aac", "flac", "wav", "ogg", "opus",
            "amr", "mid", "midi"
        )

        fun isAudioFile(fileName: String): Boolean {
            val dot = fileName.lastIndexOf('.')
            if (dot < 0 || dot == fileName.length - 1) return false
            return audioExtensions.contains(fileName.substring(dot + 1).toLowerCase())
        }

        fun getPrivateDirectory(): String {
            return privateDirectory
        }

        /** 私密内容目录根：<PrivateAlbum>/导入/ */
        fun getImportDirectory(): String {
            return importDirectory
        }

        /** 旧版路径，仅用于迁移失败时回退读取，不能再写入 */
        fun getLegacyPrivateDirectoryByType(type: Int): String {
            return when (type) {
                TYPE_IMAGE -> privateDirectory + "image/"
                TYPE_VIDEO -> privateDirectory + "video/"
                TYPE_TEXT -> privateDirectory + "text/"
                TYPE_WORKOUT -> privateDirectory + "workout/"
                else -> privateDirectory
            }
        }

        /**
         * 一次性把旧根目录下的 image/video/text/comic/workout 搬到 导入/。
         * 目标已存在时逐项合并，不覆盖同名文件；失败的文件留在旧目录，仍可由读取回退找到。
         */
        fun migratePrivateDirectoriesToImport(): Boolean {
            val root = File(privateDirectory)
            val importRoot = File(importDirectory)
            if (!importRoot.exists() && !importRoot.mkdirs()) return false

            var ok = true
            for (name in listOf("image", "video", "text", "comic", "workout")) {
                val oldDir = File(root, name)
                val newDir = File(importRoot, name)
                if (!oldDir.exists()) continue
                if (!newDir.exists() && oldDir.renameTo(newDir)) continue
                if (!mergeMove(oldDir, newDir)) ok = false
            }
            return ok
        }

        private fun mergeMove(src: File, dst: File): Boolean {
            if (!dst.exists() && !dst.mkdirs()) return false
            var ok = true
            for (child in src.listFiles() ?: return false) {
                val target = File(dst, child.name)
                if (child.isDirectory) {
                    if (target.exists()) {
                        if (!mergeMove(child, target)) ok = false
                    } else if (!child.renameTo(target)) {
                        if (!mergeMove(child, target)) ok = false
                    }
                } else {
                    if (target.exists()) {
                        // .nomedia 是纯标记文件，重复时直接丢掉源文件
                        if (child.name == ".nomedia" && child.length() == 0L) {
                            child.delete()
                        } else {
                            ok = false
                        }
                        continue
                    }
                    if (!child.renameTo(target)) ok = false
                }
            }
            if (ok) src.delete()
            return ok
        }

        /** 固定导出目录（明文），解密后的文件统一落在这里 */
        fun getExportDirectory(): String {
            return exportDirectory
        }

        /** 按文件模块返回导出目录，避免图片/视频/文档混在一起 */
        fun getExportDirectoryByType(type: Int): String {
            return when (type) {
                TYPE_IMAGE -> exportImageDirectory
                TYPE_VIDEO -> exportVideoDirectory
                TYPE_TEXT -> exportTextDirectory
                TYPE_WORKOUT -> exportWorkoutDirectory
                else -> exportDirectory
            }
        }

        fun getExportComicDirectory(): String {
            return exportComicDirectory
        }

        /** 启动时一次性创建的导出模块目录 */
        fun getExportDirectories(): List<String> {
            return listOf(
                exportImageDirectory, exportVideoDirectory, exportTextDirectory,
                exportWorkoutDirectory, exportComicDirectory
            )
        }

        fun getImagePrivateDirectory(): String {
            return imagePrivateDirectory
        }

        fun getVideoPrivateDirectory(): String {
            return videoPrivateDirectory
        }

        fun getTextPrivateDirectory(): String {
            return textPrivateDirectory
        }

        fun getComicPrivateDirectory(): String {
            return comicPrivateDirectory
        }

        /** 锻炼视频目录（与视频同样的加密存放方式，只是单独放） */
        fun getWorkoutPrivateDirectory(): String {
            return workoutPrivateDirectory
        }

        /**
         * 根据文件类型返回对应的私密目录
         * @param type 文件类型，参考 PrivateFileType
         */
        fun getPrivateDirectoryByType(type: Int): String {
            return when (type) {
                TYPE_IMAGE -> imagePrivateDirectory
                TYPE_VIDEO -> videoPrivateDirectory
                TYPE_TEXT -> textPrivateDirectory
                TYPE_WORKOUT -> workoutPrivateDirectory
                else -> privateDirectory
            }
        }
    }
}