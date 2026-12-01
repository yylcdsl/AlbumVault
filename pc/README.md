# AlbumVault Windows（AlbumQt）— 私密相册

> 本目录是 `AlbumVault` 单仓中的 Windows 子项目，构建时请先 `cd pc`。

AlbumQt 是一个 Windows 桌面端私密相册，和 Android 端 [`android/`](../android/) 共用一套“改名 + 改后缀”的
隐藏方式与跨端同步协议。图片、视频、音频、文档导入后就地重命名为
`UUID.image.private` 这类私密文件名，原目录和原位置不变；数据库记录原文件名，还原时再改回去。

> **重要：这是可见性隔离，不是机密性保护。**
> 文件内容始终是明文，后缀只让资源管理器、索引服务和缩略图缓存“看不见”它。
> 拿到文件的人可以直接用对应程序打开。不要把本项目当成加密盘或保险箱。

## 功能

- 首次设置 6 位进入口令，PBKDF2-HMAC-SHA256 存储；连续失败指数退避
- 导入文件或目录、拖放、多选；导入失败自动把文件名改回去
- 图片缩略图、视频首帧缩略图、EXIF 方向；网格 / 列表双视图
- 图片缩放切换、文本 / Markdown 阅读、PDF 内嵌预览
- 自研 FFmpeg 视频内核：独立音视频线程、拖动进度、暂停、音量、音画同步
- 音频播放；文档可交给系统关联程序打开
- 还原到原路径、回收站软删 / 恢复 / 彻底删除、重命名显示名
- 完整性检查、按目录重建索引、索引备份、清理缩略图缓存、无操作自动锁定
- 局域网跨端同步：UDP 自动发现 + TCP 直传，支持手机向 PC 发送单个 / 批量文件，PC 向手机发送文件或整部漫画
- 漫画库：本地下载目录扫描、导入 / 更新、整库或批量发送到手机

## 仓库结构

```text
src/
  app/        自检与入口辅助
  core/       命名规则、库管理、缩略图、媒体探测、漫画库、跨端同步
  data/       SQLite 连接、表结构、DAO
  ui/qml/     主界面、解锁、图库、图片 / 视频 / 文档 / PDF / 漫画页
  video/      FFmpeg 解码、音频输出、共享时钟、QML 视频纹理
  viewmodel/  图库门面与列表模型
comic-tools/  漫画下载 Web 服务与站点解析配置
docs/         开发和踩坑记录
```

## 构建环境

- Windows 10/11 x64
- Qt 6.8 LTS，`msvc2022_64` 套件（需要 Qt Quick、Multimedia、Sql、Network、Svg；可选 Qt PDF）
- Visual Studio 2022，安装“使用 C++ 的桌面开发”和 Windows SDK
- CMake 3.21+、Ninja
- FFmpeg 8.x shared 发行版，带 MSVC `.lib`（需要 `avformat`、`avcodec`、`avutil`、`swscale`、`swresample`）

构建脚本通过环境变量定位依赖，不在仓库里写死个人目录：

```bat
set "QT_ROOT=D:\Tools\Qt\6.8.3\msvc2022_64"
set "FFMPEG_ROOT=D:\Tools\ffmpeg-8.1.2-full_build-shared"

build.bat
deploy.bat
```

- `build.bat`：配置并编译到 `build\AlbumQt.exe`
- `build.bat clean`：先删除 `build\` 再全量编译
- `deploy.bat`：用 `windeployqt` 部署 Qt 运行库、QML 模块、MSVC 运行库和 FFmpeg DLL

也可以直接调用 CMake：

```bat
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH="%QT_ROOT%" ^
  -DFFMPEG_ROOT="%FFMPEG_ROOT%" ^
  -B build -S .
cmake --build build --parallel
```

`deploy.bat` 里的 `--qmldir src\ui\qml` 不能省，否则 `QtQuick.Dialogs`、`QtMultimedia`
等 QML 模块不会部署，运行时会报“模块没有安装”。

## 运行与数据目录

直接运行 `build\AlbumQt.exe`。`build\` 是完整运行时目录，不能只拷 exe 到别处。

库目录默认是 `%LOCALAPPDATA%\AlbumVault`：

- `vault.json`：库 ID、口令哈希、自动锁定分钟数
- `album.db`：文件索引
- `.cache\`：缩略图
- `logs\`：运行与自检日志
- `temp\`：交给系统程序打开时的临时明文副本，锁定后会清理

内容文件不在库里，仍然留在导入前的原目录。库目录不要放在 OneDrive、坚果云等同步盘里，
否则改名会触发云端“删除 + 重新上传”。

## 跨端同步

PC 端是服务端：

- UDP `51235` 广播服务信息，供手机自动发现
- TCP `51234` 接收手机连接与文件
- 首次配对使用 6 位配对码派生长期密钥；后续连接使用已保存的对端密钥
- 传输只发生在局域网，不经过云端

同步协议字段和帧格式在 `src/core/devicesync/`，Android 端实现位于 [`../android/sync/`](../android/sync/)。协议总说明在 [`../protocol/README.md`](../protocol/README.md)。

## 漫画下载工具

`comic-tools/` 是独立的本地 Web 服务，只用 Python 标准库加 `requests` / `beautifulsoup4`：

```bat
comic-tools\start_comic_web.bat
```

默认监听 `127.0.0.1:8765`，下载到仓库下的 `comic-library\comic`。保存路径、并发数等本机设置
写入 `comic-tools\comic_web_settings.json`，该文件已被 `.gitignore` 排除。

仓库内的 `comic_site.example.json`、`site.rehanman.json`、`site.rouman5.json` 只包含公开页面的
CSS 选择器和 Referer，不含 Cookie、账号或令牌。新增站点时请复制示例文件，不要把带登录信息的
请求头提交进来。

## 自检与回归

```bat
build\AlbumQt.exe --selftest
type %LOCALAPPDATA%\AlbumVault\logs\selftest.txt
```

自检覆盖库初始化、口令、导入 / 还原、缩略图、同步协议、漫画库等核心流程。视频解码用例需要
先设置测试视频路径：

```bat
set "ALBUMQT_TEST_VIDEO=D:\media\sample.mp4"
build\AlbumQt.exe --selftest
```

播放器界面回归：

```bat
build\AlbumQt.exe --ui-smoke "D:\media\sample.mp4"
type %LOCALAPPDATA%\AlbumVault\ui-smoke\ui-smoke.txt
```

更多播放器排障记录见 [docs/视频播放踩坑记录.md](docs/视频播放踩坑记录.md)。

## 隐私与提交约定

仓库不提交以下内容：

- 构建产物、安装包、日志、缩略图缓存
- 本机漫画库、下载内容、测试图片和测试视频
- `comic_web_settings.json`、站点 Cookie / Token / 账号配置
- `local.properties`、签名文件、`.env`、IDE 本机配置

如果要在自己的 fork 中接入私有站点或签名，请使用被忽略的本地文件，不要写进源码。
