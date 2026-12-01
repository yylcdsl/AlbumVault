package com.example.model.bean

import androidx.room.ColumnInfo
import androidx.room.Entity
import androidx.room.PrimaryKey
import com.lipeng.utils.CommonUtil
import java.io.File
import java.util.*


enum class PrivateFileType(val value: Int){
    // 4 = 锻炼视频：独立目录（导入/workout），播放/加密/发送逻辑与视频一致
    IMAGE(1), VIDEO(2), TEXT(3), WORKOUT(4)
//
//    private val innerValues = values()
//
//    fun getValue(value: Int) = innerValues.firstOrNull { it.value == value }
}

enum class PrivateFileStatus(val value: Int){
    Invalid(0), Valid(1)
}

@Entity(tableName = "private_file")
class PrivateFile(@ColumnInfo(name="id") @PrimaryKey(autoGenerate = true) val id : Int,
                  @ColumnInfo(name="name") val name : String,
                  @ColumnInfo(name="type") val type : Int,
                  @ColumnInfo(name="status") var status : Int,
                  @ColumnInfo(name="origin_name") val originName : String,
                  @ColumnInfo(name="origin_path") val originPath : String,
                  var selected: Boolean
) {
    fun getFilePath(): String {
        val path = CommonUtil.getPrivateDirectoryByType(type) + name
        if (File(path).exists()) return path
        // 迁移中断时旧文件仍在根目录模块下，读取回退到旧路径，避免整库不可见
        val legacy = CommonUtil.getLegacyPrivateDirectoryByType(type) + name
        if (File(legacy).exists()) return legacy
        return path
    }

    fun getFileType(): PrivateFileType {
        return PrivateFileType.valueOf(type.toString())
    }

    fun getFileStatus(): PrivateFileStatus {
        return PrivateFileStatus.valueOf(status.toString())
    }
}