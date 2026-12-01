cmake_minimum_required(VERSION 3.21)

project(AlbumQt VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ---------------------------------------------------------------------------
# 依赖
#   Pdf 是可选模块：本机 Qt 6.8.3 未安装 qtpdf，装了就自动启用 PDF 预览。
#   Multimedia 用于视频播放与视频首帧缩略图（Windows 后端 = FFmpeg）。
# ---------------------------------------------------------------------------
find_package(Qt6 6.8 REQUIRED COMPONENTS
    Core Gui Quick QuickControls2 Sql Concurrent Network Svg Multimedia)
find_package(Qt6 6.8 QUIET COMPONENTS Pdf)

qt_add_executable(AlbumQt WIN32
    src/main.cpp
    src/app/selftest.cpp
    src/data/privatefile.h
    src/data/database.h            src/data/database.cpp
    src/data/privatefiledao.h      src/data/privatefiledao.cpp
    src/core/namingrule.h          src/core/namingrule.cpp
    src/core/vaultmanager.h        src/core/vaultmanager.cpp
    src/core/thumbnailservice.h    src/core/thumbnailservice.cpp
    src/core/mediaprobe.h          src/core/mediaprobe.cpp
    src/core/thumbprovider.h       src/core/thumbprovider.cpp
    src/core/comiclibrary.h        src/core/comiclibrary.cpp
    src/core/comicimageprovider.h  src/core/comicimageprovider.cpp
    src/core/syncfolderdetector.h  src/core/syncfolderdetector.cpp
    src/core/devicesync/protocol.h          src/core/devicesync/protocol.cpp
    src/core/devicesync/pairingcrypto.h     src/core/devicesync/pairingcrypto.cpp
    src/core/devicesync/peerstore.h         src/core/devicesync/peerstore.cpp
    src/core/devicesync/devicesyncserver.h  src/core/devicesync/devicesyncserver.cpp
    src/core/devicesync/discovery.h         src/core/devicesync/discovery.cpp
    src/viewmodel/vaultlistmodel.h src/viewmodel/vaultlistmodel.cpp
    src/viewmodel/vault.h          src/viewmodel/vault.cpp
    src/video/yuvframe.h
    src/video/sharedclock.h
    src/video/videothread.h        src/video/videothread.cpp
    src/video/audiothread.h        src/video/audiothread.cpp
    src/video/albumvideoitem.h     src/video/albumvideoitem.cpp
)

target_include_directories(AlbumQt PRIVATE src)

# 程序图标：Windows 资源里的 exe 图标 + Qt 资源里的窗口/任务栏图标
if (WIN32)
    enable_language(RC)
    target_sources(AlbumQt PRIVATE src/app/app.rc)
endif()

qt_add_resources(AlbumQt "appicon"
    PREFIX "/"
    BASE "src/ui/assets"
    FILES
        src/ui/assets/app_icon.png
)

target_link_libraries(AlbumQt PRIVATE
    Qt6::Core
    Qt6::CorePrivate
    Qt6::Gui
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Network
    Qt6::Svg
    Qt6::Multimedia
)

if (TARGET Qt6::Pdf)
    target_link_libraries(AlbumQt PRIVATE Qt6::Pdf)
    target_compile_definitions(AlbumQt PRIVATE ALBUM_HAVE_QTPDF=1)
endif()

# DPAPI：加密保存已配对设备的长期密钥
if (WIN32)
    target_link_libraries(AlbumQt PRIVATE crypt32)
endif()

# ---------------------------------------------------------------------------
# FFmpeg：视频播放自研内核（不再依赖 Qt Multimedia 的播放/渲染路径）
#   发行版同时提供 MSVC 的 .lib 与 MinGW 的 .dll.a，本项目用 .lib。
#   只需 avformat/avcodec/avutil/swscale/swresample 五个库。
# ---------------------------------------------------------------------------
set(FFMPEG_ROOT "" CACHE PATH "FFmpeg 发行版根目录")
if (NOT FFMPEG_ROOT AND DEFINED ENV{FFMPEG_ROOT})
    set(FFMPEG_ROOT "$ENV{FFMPEG_ROOT}" CACHE PATH "FFmpeg 发行版根目录" FORCE)
endif()
if (NOT FFMPEG_ROOT)
    message(FATAL_ERROR
        "未配置 FFmpeg。请设置环境变量 FFMPEG_ROOT，或传入 "
        "-DFFMPEG_ROOT=<ffmpeg shared 发行版根目录>。")
endif()

if (EXISTS "${FFMPEG_ROOT}/include/libavformat/avformat.h")
    target_include_directories(AlbumQt PRIVATE "${FFMPEG_ROOT}/include")
    target_link_libraries(AlbumQt PRIVATE
        "${FFMPEG_ROOT}/lib/avformat.lib"
        "${FFMPEG_ROOT}/lib/avcodec.lib"
        "${FFMPEG_ROOT}/lib/avutil.lib"
        "${FFMPEG_ROOT}/lib/swscale.lib"
        "${FFMPEG_ROOT}/lib/swresample.lib"
    )
    target_compile_definitions(AlbumQt PRIVATE ALBUM_HAVE_FFMPEG=1)

    # 运行时 DLL 随编译产物一起落地，直接双击 build\AlbumQt.exe 就能跑
    add_custom_command(TARGET AlbumQt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${FFMPEG_ROOT}/bin/avformat-62.dll"
            "${FFMPEG_ROOT}/bin/avcodec-62.dll"
            "${FFMPEG_ROOT}/bin/avutil-60.dll"
            "${FFMPEG_ROOT}/bin/swscale-9.dll"
            "${FFMPEG_ROOT}/bin/swresample-6.dll"
            "$<TARGET_FILE_DIR:AlbumQt>"
        COMMENT "拷贝 FFmpeg 运行时 DLL"
    )
else()
    message(FATAL_ERROR "找不到 FFmpeg：${FFMPEG_ROOT}/include/libavformat/avformat.h")
endif()

# ---------------------------------------------------------------------------
# QML 资源：PREFIX="/qml" + BASE 目录，使 qrc 内路径与源码目录结构一致，
# 从而 QML 之间的相对导入（import "js/style.js"）可以正常工作。
# ---------------------------------------------------------------------------
qt_add_resources(AlbumQt "qml"
    PREFIX "/qml"
    BASE "src/ui/qml"
    FILES
        src/ui/qml/Main.qml
        src/ui/qml/UnlockPage.qml
        src/ui/qml/LibraryPage.qml
        src/ui/qml/ImageViewer.qml
        src/ui/qml/VideoPlayer.qml
        src/ui/qml/AudioPlayer.qml
        src/ui/qml/DocViewer.qml
        src/ui/qml/PdfViewer.qml
        src/ui/qml/ComicPage.qml
        src/ui/qml/SettingsSheet.qml
        src/ui/qml/js/style.js
)

if (WIN32)
    target_link_libraries(AlbumQt PRIVATE wtsapi32)
endif()

# 部署脚本：install 时用 windeployqt 补齐 DLL
if (WIN32)
    qt_generate_deploy_qml_app_script(
        TARGET AlbumQt
        OUTPUT_SCRIPT deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT ${deploy_script})
endif()
