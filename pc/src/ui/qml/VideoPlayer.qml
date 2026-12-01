import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AlbumVideo 1.0
import "js/style.js" as Style

// 视频播放页：画面由自研 FFmpeg 内核渲染（AlbumVideoItem），
// 不再经过 Qt Multimedia 的播放/渲染路径，因此对 fragmented mp4 也不会卡死。
Item {
    id: page
    objectName: "videoPlayerPage"

    property int recordId: -1
    property var info: vault.recordInfo(recordId)
    property bool isAudio: page.info && page.info.isAudio === true
    property bool captureMode: false
    property bool resumeAfterCapture: false
    property string captureError: ""
    property string captureToast: ""

    signal closed()

    focus: true

    Rectangle { anchors.fill: parent; color: "#050607" }

    VideoItem {
        id: videoView
        visible: !page.isAudio
        anchors.fill: parent
        anchors.topMargin: 56
        anchors.bottomMargin: page.captureMode ? 88 : 76
        volume: 0.9
        source: page.info && page.info.url ? page.info.url : ""
    }

    // 音频文件：换成纯音频播放页，避免 FFmpeg 视频线程因为没有视频流而报错
    AudioPlayer {
        id: audioPage
        anchors.fill: parent
        visible: page.isAudio
        active: page.isAudio
        recordId: page.recordId
        onClosed: page.closed()
    }

    // 画面中央的状态提示
    Text {
        anchors.centerIn: parent
        visible: !page.captureMode && videoView.errorText.length > 0
        text: videoView.errorText
        color: Style.textDim
        font.pixelSize: 14
    }

    // 顶部
    Rectangle {
        visible: !page.isAudio
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 56
        color: "#cc0e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 12

            Label {
                text: page.info && page.info.name ? page.info.name : ""
                color: Style.text
                font.pixelSize: 14
                elide: Text.ElideMiddle
                Layout.maximumWidth: 520
            }

            Label {
                text: page.info && page.info.sizeText ? page.info.sizeText : ""
                color: Style.textFaint
                font.pixelSize: 12
            }

            // 播放时显示原始分辨率（首帧解出来后才有值）
            Label {
                id: resolutionLabel
                visible: videoView.videoWidth > 0
                text: videoView.resolutionText
                color: Style.textFaint
                font.pixelSize: 12
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                width: 32; height: 32; radius: 8
                color: closeMouse.containsMouse ? Style.surfaceHover : "transparent"
                Text { anchors.centerIn: parent; text: "✕"; color: Style.text; font.pixelSize: 16 }
                MouseArea {
                    id: closeMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.closed()
                }
            }
        }
    }

    // 播放控制条
    Rectangle {
        visible: !page.captureMode && !page.isAudio
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 76
        color: "#cc0e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 12

            Rectangle {
                width: 40; height: 40; radius: 20
                color: playMouse.pressed ? Style.accentDim : Style.accent
                Text {
                    anchors.centerIn: parent
                    text: videoView.playing ? "❚❚" : "▶"
                    color: "#ffffff"
                    font.pixelSize: 15
                }
                MouseArea {
                    id: playMouse
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: videoView.toggle()
                }
            }

            Button {
                text: "截图"
                enabled: videoView.durationMs > 0
                onClicked: page.beginCapture()
            }

            Label {
                // 拖动时显示即将跳到的位置，松手后再回到真实播放位置
                text: page.timeText(seekBar.pressed ? seekBar.value : videoView.positionMs)
                color: Style.textDim
                font.pixelSize: 12
            }

            Slider {
                id: seekBar
                Layout.fillWidth: true
                from: 0
                to: Math.max(1, videoView.durationMs)
                value: videoView.positionMs
                // 播放中只在松手时 seek：拖动过程中每移动一下都 seek 会让音频输出设备
                // 反复重建校准，听感上是声音断续、画面又跟着音频时钟变成慢放。
                // 暂停时没有音频顾虑，按固定间隔预览目标位置的画面。
                onPressedChanged: {
                    if (pressed) {
                        if (!videoView.playing)
                            scrubTimer.start()
                    } else {
                        scrubTimer.stop()
                        videoView.seekTo(Math.round(value))
                        // 拖动会破坏 value 的绑定，松手后重新接回播放位置
                        value = Qt.binding(function() { return videoView.positionMs })
                    }
                }

                // 默认样式的拖动按钮偏大，这里收小并压缩轨道，避免挡住进度条两端的文字
                handle: Rectangle {
                    x: seekBar.leftPadding + seekBar.visualPosition
                       * (seekBar.availableWidth - width)
                    y: seekBar.topPadding + (seekBar.availableHeight - height) / 2
                    implicitWidth: 12
                    implicitHeight: 12
                    width: 12
                    height: 12
                    radius: 6
                    color: seekBar.pressed ? Style.accentDim : Style.accent
                }
                background: Rectangle {
                    x: seekBar.leftPadding
                    y: seekBar.topPadding + (seekBar.availableHeight - height) / 2
                    implicitWidth: 120
                    implicitHeight: 4
                    width: seekBar.availableWidth
                    height: 4
                    radius: 2
                    color: Style.border
                    Rectangle {
                        width: seekBar.visualPosition * parent.width
                        height: parent.height
                        radius: parent.radius
                        color: Style.accent
                    }
                }
            }

            Label {
                text: page.timeText(videoView.durationMs)
                color: Style.textDim
                font.pixelSize: 12
            }

            Label {
                visible: videoView.errorText.length > 0
                text: videoView.errorText
                color: Style.danger
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.maximumWidth: 220
            }
        }
    }

    // 截图选帧控制条：沿用播放器画面作为预览，避免把帧写到临时图片再显示。
    Rectangle {
        visible: page.captureMode
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 88
        color: "#f20e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 10

            Label {
                text: "截图选帧"
                color: Style.text
                font.pixelSize: 13
            }
            Button {
                text: "上一帧"
                enabled: !videoView.frameStepping && videoView.positionMs > 0
                onClicked: videoView.stepFrame(-1)
            }
            Button {
                text: "下一帧"
                enabled: !videoView.frameStepping && videoView.positionMs < videoView.durationMs - 1
                onClicked: videoView.stepFrame(1)
            }
            Label {
                text: videoView.frameStepping ? "正在定位…" : page.frameTimeText(videoView.positionMs)
                color: Style.textDim
                font.pixelSize: 12
                Layout.minimumWidth: 82
            }
            Label {
                visible: page.captureError.length > 0
                text: page.captureError
                color: Style.danger
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.maximumWidth: 220
            }
            Item { Layout.fillWidth: true }
            Button {
                text: "取消"
                onClicked: page.endCapture(true)
            }
            Button {
                text: "保存到图片"
                highlighted: true
                enabled: !videoView.frameStepping
                onClicked: page.saveCapture()
            }
        }
    }

    Rectangle {
        visible: page.captureToast.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 94
        width: toastText.implicitWidth + 32
        height: 38
        radius: 19
        color: "#e6262d36"
        Label {
            id: toastText
            anchors.centerIn: parent
            text: page.captureToast
            color: Style.text
            font.pixelSize: 13
        }
    }

    Timer {
        id: captureToastTimer
        interval: 2200
        onTriggered: page.captureToast = ""
    }

    // 暂停拖动时的画面预览节流：太密会让关键帧回退解码占满主线程
    Timer {
        id: scrubTimer
        interval: 90
        repeat: true
        onTriggered: videoView.previewSeek(Math.round(seekBar.value))
    }

    function timeText(ms) {
        if (!ms || ms <= 0)
            return "00:00"
        const total = Math.floor(ms / 1000)
        const m = Math.floor(total / 60)
        const s = total % 60
        return (m < 10 ? "0" + m : m) + ":" + (s < 10 ? "0" + s : s)
    }

    function frameTimeText(ms) {
        const value = Math.max(0, ms || 0)
        return timeText(value) + "." + ("00" + (value % 1000)).slice(-3)
    }

    function beginCapture() {
        captureToast = ""
        captureError = ""
        resumeAfterCapture = videoView.playing
        videoView.pause()
        captureMode = true
    }

    function endCapture(resumePlayback) {
        captureMode = false
        captureError = ""
        if (resumePlayback && resumeAfterCapture)
            videoView.play()
    }

    function saveCapture() {
        if (videoView.frameStepping)
            return
        const id = vault.importVideoFrame(videoView.captureImage(), recordId, videoView.positionMs)
        if (id < 0) {
            captureError = vault.notice
            return
        }
        captureMode = false
        captureError = ""
        captureToast = "截图已保存到图片分类"
        captureToastTimer.restart()
    }

    onRecordIdChanged: {
        page.info = vault.recordInfo(recordId)
        page.isAudio = page.info && page.info.isAudio === true
        page.captureMode = false
        page.captureError = ""
        page.captureToast = ""
        if (page.info && page.info.url && !page.isAudio)
            videoView.play()
    }

    Keys.onEscapePressed: {
        if (page.captureMode)
            page.endCapture(true)
        else
            page.closed()
    }
    Keys.onLeftPressed: if (page.captureMode) videoView.stepFrame(-1)
    Keys.onRightPressed: if (page.captureMode) videoView.stepFrame(1)
    Keys.onSpacePressed: if (!page.captureMode && !page.isAudio) videoView.toggle()

    Component.onCompleted: {
        page.isAudio = page.info && page.info.isAudio === true
        if (page.info && page.info.url && !page.isAudio)
            videoView.play()
    }
    Component.onDestruction: videoView.stop()
}
