import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "js/style.js" as Style

Item {
    id: page

    property int recordId: -1
    property real zoom: 1
    property var info: vault.recordInfo(recordId)

    signal closed()

    focus: true

    Rectangle { anchors.fill: parent; color: "#08090b" }

    Image {
        id: img
        anchors.fill: parent
        anchors.topMargin: 56
        anchors.bottomMargin: 48
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        source: page.info.url ? String(page.info.url) : ""
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        cache: false
        scale: page.zoom
        smooth: true

        Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutQuad } }

        WheelHandler {
            onWheel: function (event) {
                const step = event.angleDelta.y > 0 ? 0.15 : -0.15
                page.zoom = Math.max(1, Math.min(4, page.zoom + step))
            }
        }

        TapHandler {
            onDoubleTapped: page.zoom = page.zoom > 1 ? 1 : 2
        }
    }

    // 顶部信息条
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 56
        color: "#cc0e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 12
            spacing: 10

            Label {
                text: page.info.name ? page.info.name : ""
                color: Style.text
                font.pixelSize: 14
                elide: Text.ElideMiddle
                Layout.maximumWidth: 520
            }

            Label {
                text: (page.info.sizeText ? page.info.sizeText : "")
                      + (page.info.timeText ? "   ·   " + page.info.timeText : "")
                color: Style.textFaint
                font.pixelSize: 12
            }

            // 原始分辨率：优先用库里记录的宽高，老记录没有时退回已解码图片的真实尺寸
            Label {
                id: resolutionLabel
                visible: text.length > 0
                text: page.info.width > 0 && page.info.height > 0
                      ? page.info.width + "×" + page.info.height
                      : (img.sourceSize.width > 0
                         ? img.sourceSize.width + "×" + img.sourceSize.height : "")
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

    // 底部：切换与提示
    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 48
        color: "#cc0e1014"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 12

            Label {
                text: page.info.missing ? "文件不在原位，可能已被移动或删除" : "滚轮缩放 · 双击切换 1x/2x · Esc 关闭"
                color: page.info.missing ? Style.warning : Style.textFaint
                font.pixelSize: 11
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                width: 32; height: 28; radius: 6
                color: prevMouse.containsMouse ? Style.surfaceHover : "transparent"
                Text { anchors.centerIn: parent; text: "◀"; color: Style.textDim; font.pixelSize: 14 }
                MouseArea {
                    id: prevMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.step(-1)
                }
            }

            Rectangle {
                width: 32; height: 28; radius: 6
                color: nextMouse.containsMouse ? Style.surfaceHover : "transparent"
                Text { anchors.centerIn: parent; text: "▶"; color: Style.textDim; font.pixelSize: 14 }
                MouseArea {
                    id: nextMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.step(1)
                }
            }
        }
    }

    function step(delta) {
        const next = vault.neighborId(page.recordId, delta)
        if (next >= 0) {
            page.recordId = next
            page.info = vault.recordInfo(next)
            page.zoom = 1
        }
    }

    // 由 Main.qml 赋值后需要刷新一次 info
    onRecordIdChanged: {
        page.info = vault.recordInfo(recordId)
        page.zoom = 1
    }

    Keys.onEscapePressed: page.closed()
    Keys.onLeftPressed: page.step(-1)
    Keys.onRightPressed: page.step(1)
}
