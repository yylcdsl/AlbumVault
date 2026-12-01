# AlbumVault Android（Album）— 私密相册

> 本目录是 `AlbumVault` 单仓中的 Android 子项目，构建时请先 `cd android`。

Android 端私密相册，与 Windows 端 [`pc/`](../pc/) 共用“改名 + 改后缀”的隐藏方式和跨端同步协议。
导入的图片、视频、音频、文档会就地改名为 `UUID.image.private` 这类私密文件名，原目录不变；
应用数据库记录原文件名，导出或还原时再改回去。

> **重要：这是可见性隔离，不是机密性保护。**
> 文件内容始终是明文，后缀只是让相册、文件管理器和媒体扫描器“看不见”它。
> 拿到文件的人仍然可以直接打开。不要把本应用当成加密盘。

## 功能

- 首次启动设置 6 位进入口令，之后可改用指纹解锁
- 图片、视频、音频、文本 / Markdown、PDF 浏览
- 导入、导出、重命名、回收站、批量选择与排序
- 私密文件列表、网格 / 列表视图、缩略图
- 漫画模块：章节阅读、隐藏章节 / 页面、整库接收
- 跨端同步：自动发现 PC、配对码连接、手机向 PC 发送文件、PC 向手机发送漫画包
- 无操作自动锁定；设置侧边栏可修改口令、指纹开关和自动锁定时间

## 模块

```text
app/        界面、Activity、Fragment、Adapter、设置与漫画阅读
model/      PrivateFile 数据模型、SQLite 数据库、DAO
sync/       发现、配对、协议帧、TCP 传输、漫画包接收
utils/      文件与存储工具
viewmodel/  页面状态、导入导出、列表与业务逻辑
```

## 构建

环境要求：

- JDK 8 或 11
- Android SDK Platform 29、Build Tools 29.0.3
- Gradle Wrapper 会下载 Gradle 6.1.1，首次构建需要网络
- Android Gradle Plugin 4.0.1、Kotlin 1.3.72

在 Android Studio 中打开本目录（`android/`），等待 Gradle 同步完成；或命令行构建：

```bat
gradlew.bat assembleDebug
```

产物在 `app\build\outputs\apk\debug\`。

`local.properties` 由本机生成，已在 `.gitignore` 中排除。若命令行找不到 SDK，手动创建：

```properties
sdk.dir=D:\\Android\\Sdk
```

Release 构建当前没有配置签名。需要发布时，在本机创建 `keystore.properties` 和 keystore 文件，
并在 `app/build.gradle` 中读取；不要把密钥、口令或签名文件提交到仓库。

## 首次使用

1. 授予存储读写权限。
2. 输入 6 位口令，再输入一次确认；口令只保存在本机。
3. 可选开启指纹解锁。
4. 从相册或文件选择器导入文件，文件会就地改名并加入私密索引。

忘记口令需要清除应用数据后重新开始；已经导入的文件不会被删除，但索引会丢失。

## 权限

- `READ_EXTERNAL_STORAGE` / `WRITE_EXTERNAL_STORAGE`：读取和改名导入文件
- `INTERNET` / `ACCESS_NETWORK_STATE`：局域网跨端同步
- `USE_FINGERPRINT` / `USE_BIOMETRIC`：指纹解锁

应用声明 `android:allowBackup="false"`，避免口令和索引被系统备份到云端。

## 跨端同步

手机作为客户端连接同一局域网内的 PC：

- UDP `51235` 监听 PC 的发现广播
- TCP `51234` 连接 PC 同步服务
- 首次配对输入 PC 显示的 6 位配对码，双方保存长期密钥
- 支持单文件、批量文件、整部漫画包；漫画包由 PC 端打包后发送

协议常量与帧格式在 `sync/src/main/java/com/example/sync/protocol/`，协议总说明在 [`../protocol/README.md`](../protocol/README.md)。

## 隐私说明

- 源码不包含默认口令、账号、Cookie、Token 或签名密钥。
- 应用不会把文件路径和原文件名写入日志。
- `comic-test/`、`comic-backup/`、UI dump、测试截图和临时索引均在 `.gitignore` 中。
- 口令保存在应用私有的 `SharedPreferences` 中，属于应用级访问控制，不是系统级加密存储；
  对高强度保密场景，应结合系统锁屏、文件加密或专用加密容器使用。

## 测试

```bat
gradlew.bat test
```

`sync` 模块的 `ProtocolVectorTest` 校验协议字段与帧编码。Android 仪器测试需要连接设备或模拟器：

```bat
gradlew.bat connectedAndroidTest
```
