import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import "js/style.js" as Style

// 音频播放页：音频在数据层归入视频类型（共用 .video.private 与同步协议 2），
// 播放时不再走 FFmpeg 视频解码，改用 Qt Multimedia 的纯音频路径。
Item {
    id: page
    objectName: "audioPlayerPage"

    property int recordId: -1
    property var info: vault.recordInfo(recordId)
    property bool active: false

    signal closed()

    focus: true

    Rectangle { anchors.fill: parent; color: "#050607" }

    MediaPlayer {
        id: audioPlayer
        source: page.active && page.info && page.info.url ? page.info.url : ""
        audioOutput: AudioOutput { volume: 0.9 }

        onPlaybackStateChanged: if (playbackState === MediaPlayer.StoppedState
                                     && position > 0 && duration > 0
                                     && position >= duration - 50)
            page.finished = true
        onErrorOccurred: page.errorText = errorString
        onMediaStatusChanged: {
            // 刚切到音频时 source 往往还没解析完，play() 会被丢掉；
            // 等 Loaded/Buffered 后再补一次自动播放。
            if (page.autoPlayPending
                    && (mediaStatus === MediaPlayer.LoadedMedia
                        || mediaStatus === MediaPlayer.BufferedMedia)) {
                page.autoPlayPending = false
                audioPlayer.play()
            }
        }
    }

    property bool autoPlayPending: false

    property bool finished: false
    property string errorText: ""
    readonly property int playbackPosition: audioPlayer.position
    readonly property int playbackDuration: audioPlayer.duration
    readonly property bool isPlaying: audioPlayer.playbackState === MediaPlayer.PlayingState

    onActiveChanged: {
        if (active) {
            page.finished = false
            page.errorText = ""
            page.autoPlayPending = true
            if (page.info && page.info.url)
                audioPlayer.play()
        } else {
            page.autoPlayPending = false
            audioPlayer.stop()
        }
    }

    // 封面 / 曲名
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 80, 420)
        spacing: 14

        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 112
            Layout.preferredHeight: 112
            implicitWidth: 112
            implicitHeight: 112
            radius: 24
            color: "#1b2030"
            border.width: 1
            border.color: "#30384a"

            Text {
                anchors.centerIn: parent
                text: "♫"
                color: "#8f9cff"
                font.pixelSize: 56
            }
        }

        Label {
            Layout.fillWidth: true
            text: page.info && page.info.name ? page.info.name : ""
            color: Style.text
            font.pixelSize: 20
            font.bold: true
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideMiddle
        }

        Label {
            Layout.fillWidth: true
            text: [
                page.info && page.info.sizeText ? page.info.sizeText : "",
                audioPlayer.duration > 0 ? page.timeText(audioPlayer.duration) : "",
                "音频"
            ].filter(function (s) { return s.length > 0 }).join("   ·   ")
            color: Style.textFaint
            font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
        }

        Label {
            Layout.fillWidth: true
            visible: page.errorText.length > 0
            text: page.errorText
            color: Style.danger
            font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }
    }

    // 顶部：文件名 + 关闭
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 56
        color: "#cc0e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 12
            spacing: 12

            Label {
                text: page.info && page.info.name ? page.info.name : ""
                color: Style.text
                font.pixelSize: 14
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }

            Rectangle {
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                implicitWidth: 32
                implicitHeight: 32
                radius: 8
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

    // 底部：播放/暂停、进度、时长
    Rectangle {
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
                Layout.preferredWidth: 40
                Layout.preferredHeight: 40
                implicitWidth: 40
                implicitHeight: 40
                radius: 20
                color: playMouse.pressed ? Style.accentDim : Style.accent
                Text {
                    anchors.centerIn: parent
                    text: audioPlayer.playbackState === MediaPlayer.PlayingState ? "❚❚" : "▶"
                    color: "#ffffff"
                    font.pixelSize: 15
                }
                MouseArea {
                    id: playMouse
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.toggle()
                }
            }

            Label {
                text: page.timeText(seekBar.pressed ? seekBar.value : audioPlayer.position)
                color: Style.textDim
                font.pixelSize: 12
            }

            Slider {
                id: seekBar
                Layout.fillWidth: true
                from: 0
                to: Math.max(1, audioPlayer.duration)
                value: audioPlayer.position

                onPressedChanged: {
                    if (!pressed) {
                        audioPlayer.position = Math.round(value)
                        value = Qt.binding(function () { return audioPlayer.position })
                    }
                }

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
                text: page.timeText(audioPlayer.duration)
                color: Style.textDim
                font.pixelSize: 12
            }
        }
    }

    function timeText(ms) {
        if (!ms || ms <= 0)
            return "00:00"
        const total = Math.floor(ms / 1000)
        const m = Math.floor(total / 60)
        const s = total % 60
        return (m < 10 ? "0" + m : m) + ":" + (s < 10 ? "0" + s : s)
    }

    function toggle() {
        if (audioPlayer.playbackState === MediaPlayer.PlayingState)
            audioPlayer.pause()
        else {
            if (page.finished || (audioPlayer.duration > 0
                                  && audioPlayer.position >= audioPlayer.duration - 50)) {
                audioPlayer.position = 0
            }
            page.finished = false
            audioPlayer.play()
        }
    }

    onRecordIdChanged: {
        page.finished = false
        page.errorText = ""
        page.autoPlayPending = page.active
        if (page.active && page.info && page.info.url)
            audioPlayer.play()
    }

    Keys.onEscapePressed: page.closed()
    Keys.onSpacePressed: page.toggle()

    Component.onCompleted: {
        if (page.active) {
            page.autoPlayPending = true
            if (page.info && page.info.url)
                audioPlayer.play()
        }
    }
    Component.onDestruction: audioPlayer.stop()
}
