import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "js/style.js" as Style

Item {
    id: page

    property int recordId: -1
    property var info: vault.recordInfo(recordId)
    // PDF 且当前构建带 Qt PDF 时，交给 PdfViewer 渲染，文本区让位
    property bool usePdfViewer: info.isPdf === true && vault.pdfAvailable
    property bool isTxt: info.name ? String(info.name).toLowerCase().endsWith(".txt") : false
    property bool editing: false
    property string editError: ""
    property string saveState: ""

    signal closed()

    focus: true

    Rectangle { anchors.fill: parent; color: Style.bg }

    // 顶部
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 56
        color: Style.surface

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

            Item { Layout.fillWidth: true }

            Label {
                visible: page.editError.length > 0 || page.saveState.length > 0
                text: page.editError.length > 0 ? page.editError : page.saveState
                color: page.editError.length > 0 ? Style.danger : Style.success
                font.pixelSize: 12
                elide: Text.ElideRight
                Layout.maximumWidth: 220
            }

            Rectangle {
                visible: page.isTxt && !page.usePdfViewer
                width: 64; height: 30; radius: 8
                color: editMouse.containsMouse ? Style.surfaceHover : Style.surfaceAlt
                border.width: 1
                border.color: page.editing ? Style.accent : Style.border
                Text {
                    anchors.centerIn: parent
                    text: page.editing ? "保存" : "编辑"
                    color: Style.text
                    font.pixelSize: 12
                }
                MouseArea {
                    id: editMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.editing ? page.saveText() : page.beginEdit()
                }
            }

            Rectangle {
                width: 96; height: 30; radius: 8
                color: openMouse.containsMouse ? Style.surfaceHover : Style.surfaceAlt
                border.width: 1
                border.color: Style.border
                Text {
                    anchors.centerIn: parent
                    text: "用系统程序打开"
                    color: Style.text
                    font.pixelSize: 12
                }
                MouseArea {
                    id: openMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: vault.openExternally(page.recordId)
                }
            }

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

    ScrollView {
        id: textScroll
        anchors.fill: parent
        anchors.topMargin: 56
        visible: !page.usePdfViewer

        TextArea {
            id: docArea
            text: vault.docHtml(page.recordId)
            textFormat: page.editing ? TextEdit.PlainText : TextEdit.RichText
            readOnly: !page.editing
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            color: Style.text
            font.pixelSize: 14
            padding: 24
            background: Rectangle { color: Style.bg }
        }
    }

    Loader {
        anchors.fill: parent
        anchors.topMargin: 56
        active: page.usePdfViewer
        visible: active
        source: page.usePdfViewer ? "PdfViewer.qml" : ""
        onLoaded: {
            item.recordId = page.recordId
            item.source = page.info.url ? String(page.info.url) : ""
        }
        onActiveChanged: {
            if (active && item) {
                item.recordId = page.recordId
                item.source = page.info.url ? String(page.info.url) : ""
            }
        }
    }

    function beginEdit() {
        const sourceText = vault.docText(recordId)
        editError = ""
        saveState = ""
        editing = true
        docArea.text = sourceText
        docArea.cursorPosition = 0
        docArea.forceActiveFocus()
    }

    function saveText() {
        if (!vault.saveDocText(recordId, docArea.text)) {
            editError = vault.notice
            return
        }

        editing = false
        editError = ""
        docArea.text = vault.docHtml(recordId)
        info = vault.recordInfo(recordId)
        saveState = "已保存"
        savedTimer.restart()
    }

    Timer {
        id: savedTimer
        interval: 1800
        onTriggered: page.saveState = ""
    }

    onRecordIdChanged: {
        page.info = vault.recordInfo(recordId)
        page.editing = false
        page.editError = ""
        page.saveState = ""
        docArea.text = vault.docHtml(recordId)
    }

    Keys.onEscapePressed: page.closed()
}
