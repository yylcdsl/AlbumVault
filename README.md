# AlbumVault — 跨端私密相册

AlbumVault 是一套 Windows + Android 的本地私密相册，由两个可以配合使用的子项目组成：

- `pc/`：Windows 桌面端 `AlbumQt`，负责桌面图库、视频 / 音频 / 文档浏览、漫画库和局域网同步服务端。
- `android/`：Android 端 `Album`，负责手机图库、私密文件、漫画阅读和局域网同步客户端。

两端共用同一套“改名 + 改后缀”的隐藏方式和同一版跨端同步协议。图片、视频、音频、文档导入后就地重命名为 `UUID.image.private` 这类私密文件名，原目录和位置不变；数据库记录原文件名，还原时再改回去。

> **重要：这是可见性隔离，不是机密性保护。**
> 文件内容始终是明文，后缀只让资源管理器、相册、索引服务和缩略图缓存“看不见”它。
> 拿到文件的人仍然可以用对应程序打开。不要把本项目当成加密盘或保险箱。

## 两端如何配合

| 组件 | 平台 | 同步角色 | 构建入口 |
| --- | --- | --- | --- |
| `pc/` | Windows 10/11 x64 | 服务端：UDP 广播 + TCP 接收 | `pc\build.bat` |
| `android/` | Android | 客户端：发现 PC、配对、收发文件 | `android\gradlew.bat` |

- 协议版本：`1`
- 发现：UDP `51235`，服务标识 `album-sync`
- 传输：TCP `51234`
- 配对：首次输入 PC 显示的 6 位配对码，双方用 PBKDF2-HMAC-SHA256 派生长期密钥
- 传输范围：同一局域网，不经过云端
- 文件方向：Android 向 PC 发送单个 / 批量文件；PC 向 Android 发送文件或整部漫画包

协议细节和固定测试向量见 [`protocol/README.md`](protocol/README.md)。

## 仓库结构

```text
AlbumVault/
├─ README.md              产品说明、两端关系、构建入口
├─ protocol/
│  ├─ README.md           协议 v1：端口、帧、配对、传输流程
│  └─ vectors.json        双端共用的固定测试向量记录
├─ pc/                    Windows 端 AlbumQt
│  ├─ CMakeLists.txt
│  ├─ build.bat
│  ├─ deploy.bat
│  └─ src/
└─ android/               Android 端 Album
   ├─ settings.gradle
   ├─ app/
   ├─ model/
   ├─ sync/
   ├─ utils/
   └─ viewmodel/
```

两个子项目保留各自的构建系统和运行目录，不强行合并成一套构建脚本。

## 快速开始

### Windows 端

需要 Qt 6.8 `msvc2022_64`、Visual Studio 2022 C++ 工具、CMake、Ninja、FFmpeg 8.x shared。先设置依赖根目录，再在 `pc/` 下构建：

```bat
cd pc
set "QT_ROOT=D:\Tools\Qt\6.8.3\msvc2022_64"
set "FFMPEG_ROOT=D:\Tools\ffmpeg-8.1.2-full_build-shared"
build.bat
deploy.bat
```

产物是 `pc\build\AlbumQt.exe`。详细说明见 [`pc/README.md`](pc/README.md)。

### Android 端

需要 JDK 8 或 11、Android SDK Platform 29、Build Tools 29.0.3。用 Android Studio 打开 `android/` 目录，或在命令行构建：

```bat
cd android
gradlew.bat assembleDebug
```

产物在 `android\app\build\outputs\apk\debug\`。详细说明见 [`android/README.md`](android/README.md)。

## 首次使用

1. PC 端首次启动设置 6 位进入口令；Android 端首次启动同样设置 6 位口令。
2. 两端连接同一局域网，PC 打开“设备同步”，把显示的 6 位配对码输入 Android。
3. 配对成功后即可从手机向 PC 发送文件，或从 PC 向手机发送漫画。
4. 忘记口令只能清除应用数据 / 库配置后重新开始；已经导入的文件不会被删除，但索引会丢失。

## 隐私与提交约定

- 仓库不包含默认口令、账号、Cookie、Token 或签名密钥。
- Android 端 `allowBackup="false"`，避免口令和索引进入系统云备份。
- 两端日志不输出私密文件原始路径和原文件名。
- `local.properties`、构建产物、APK / AAB、日志、签名文件、本机漫画库和下载内容均不提交。
- 旧的本机路径和个人目录已在源码中清理；构建依赖通过环境变量传入。

## 版本与发布

桌面端和 Android 端可以独立发版，建议使用带前缀的标签：

- `pc-v1.2.0`
- `android-v1.3.0`

发布说明中写清楚配套的协议版本。协议版本变化时，必须同时修改 `pc/src/core/devicesync/`、`android/sync/` 和 `protocol/`。
