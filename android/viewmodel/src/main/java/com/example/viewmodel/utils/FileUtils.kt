package com.example.viewmodel.utils

import android.app.Application
import android.content.ContentResolver
import android.content.ContentUris
import android.database.Cursor
import android.net.Uri
import android.os.Environment
import android.provider.MediaStore
import com.lipeng.utils.CommonUtil
import java.io.*
import java.nio.channels.FileChannel
import java.util.*


class FileUtils {
    companion object {
        // 加密文件后缀，按类型区分
        private const val SUFFIX_IMAGE = ".image.private"
        private const val SUFFIX_VIDEO = ".video.private"
        private const val SUFFIX_TEXT = ".text.private"
        private const val SUFFIX_PDF = ".pdf.private"
        private const val SUFFIX_MARKDOWN = ".md.private"

        fun getPrivateDirectory(): String {
            return CommonUtil.getPrivateDirectory()
        }

        /**
         * 根据文件类型返回对应的私密存放目录
         */
        fun getPrivateDirectory(type: Int): String {
            return CommonUtil.getPrivateDirectoryByType(type)
        }

        /**
         * 根据文件类型生成加密后的文件名，后缀可区分图片/视频/文本/pdf
         * @param originName 原始文件名，文本类型下用于区分 txt/pdf
         */
        fun getPrivateFileName(type: Int, originName: String = ""): String {
            val suffix = when (type) {
                com.example.model.bean.PrivateFileType.IMAGE.value -> SUFFIX_IMAGE
                com.example.model.bean.PrivateFileType.VIDEO.value -> SUFFIX_VIDEO
                // 锻炼视频沿用视频后缀，播放器/缩略图按视频解码
                com.example.model.bean.PrivateFileType.WORKOUT.value -> SUFFIX_VIDEO
                com.example.model.bean.PrivateFileType.TEXT.value -> when {
                    originName.endsWith(".pdf", ignoreCase = true) -> SUFFIX_PDF
                    originName.endsWith(".md", ignoreCase = true) -> SUFFIX_MARKDOWN
                    else -> SUFFIX_TEXT
                }
                else -> SUFFIX_IMAGE
            }
            return UUID.randomUUID().toString() + suffix
        }

        fun deleteFile(path: String) {
            var file = File(path)
            file.delete()
        }

        fun renameFile(src: String, dest: String): Boolean {
            var result = false
            if (src.isEmpty() or dest.isEmpty()) {
                return result
            }

            val destFile = File(dest)
            if (destFile != null && destFile.exists()) {
                destFile.delete() // delete file
            }

            val srcFile = File(src)

            return srcFile.renameTo(destFile)
        }
    }
}