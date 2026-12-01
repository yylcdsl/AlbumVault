import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "js/style.js" as Style

Popup {
    id: sheet

    property string statusLine: ""

    modal: true
    width: 500
    height: Math.min(640, sheetColumn.implicitHeight + 48)
    anchors.centerIn: Overlay.overlay
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        color: Style.surface
        radius: Style.radius
        border.width: 1
        border.color: Style.border
    }

    component FlatButton: Rectangle {
        id: btn
        property string label: ""
        property bool primary: false
        property bool danger: false
        property bool usable: true
        signal clicked()

        implicitWidth: Math.max(78, btnText.implicitWidth + 26)
        implicitHeight: 32
        radius: Style.radiusSmall
        color: !usable ? Style.surfaceAlt
               : primary ? (btnMouse.pressed ? "#3f7ce0" : Style.accent)
               : danger ? (btnMouse.pressed ? "#c94a42" : "#3a2226")
               : (btnMouse.pressed ? Style.surfaceHover : Style.surfaceAlt)
        border.width: 1
        border.color: danger ? Style.danger : (primary ? "transparent" : Style.border)
        opacity: usable ? 1 : 0.45

        Text {
            id: btnText
            anchors.centerIn: parent
            text: btn.label
            font.pixelSize: 12
            color: primary ? "#ffffff" : (danger ? Style.danger : Style.text)
        }

        MouseArea {
            id: btnMouse
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: if (btn.usable) btn.clicked()
        }
    }

    component Field: TextField {
        id: control
        Layout.fillWidth: true
        color: Style.text
        placeholderTextColor: Style.textFaint
        font.pixelSize: 13
        leftPadding: 10
        rightPadding: 10
        topPadding: 8
        bottomPadding: 8
        background: Rectangle {
            color: Style.surfaceAlt
            radius: Style.radiusSmall
            border.width: 1
            border.color: control.activeFocus ? Style.accent : Style.border
        }
    }

    // 格子式口令输入（和锁屏页一致）：输入过的格子显示圆点，能看清已经输了几位
    component PinField: Item {
        id: pin

        property int slots: 6
        property alias text: pinInput.text
        signal accepted()

        implicitHeight: 46
        height: 46

        function focusInput() { pinInput.forceActiveFocus() }
        function clear() { pinInput.text = "" }

        Row {
            id: boxRow
            anchors.fill: parent
            spacing: 8

            readonly property int cellCount: Math.max(pin.slots, pinInput.text.length)
            readonly property real cellW: (width - spacing * (cellCount - 1)) / cellCount

            Repeater {
                model: boxRow.cellCount

                Rectangle {
                    width: boxRow.cellW
                    height: boxRow.height
                    radius: 7
                    color: "#F4F5F7"
                    border.width: 1
                    border.color: (pinInput.activeFocus
                                   && index === Math.min(pinInput.text.length, boxRow.cellCount - 1))
                                  ? Style.accent : "#DCDFE4"

                    Rectangle {
                        visible: index < pinInput.text.length
                        width: 8
                        height: 8
                        radius: 4
                        anchors.centerIn: parent
                        color: "#1B1D21"
                    }
                }
            }
        }

        TextInput {
            id: pinInput
            anchors.fill: parent
            opacity: 0
            color: "transparent"
            selectionColor: "transparent"
            cursorVisible: false
            font.pixelSize: 1
            inputMethodHints: Qt.ImhDigitsOnly
            maximumLength: 16
            onAccepted: pin.accepted()
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.IBeamCursor
            onClicked: pinInput.forceActiveFocus()
        }
    }

    component SectionTitle: Label {
        color: Style.textDim
        font.pixelSize: 12
        font.bold: true
    }

    contentItem: ScrollView {
        id: sheetScroll
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            id: sheetColumn
            width: sheetScroll.availableWidth
            spacing: 10

        // 标题
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 18
            Layout.bottomMargin: 0

            Label {
                text: "设置"
                color: Style.text
                font.pixelSize: 18
                font.bold: true
            }
            Item { Layout.fillWidth: true }
            FlatButton {
                label: "关闭"
                onClicked: sheet.close()
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 18
            Layout.topMargin: 6
            spacing: 12

            SectionTitle { text: "自动锁定" }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    text: "无操作 " + vault.lockMinutes + " 分钟后自动锁定"
                    color: Style.text
                    font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                FlatButton { label: "−"; onClicked: vault.setLockMinutes(Math.max(0, vault.lockMinutes - 1)) }
                FlatButton { label: "+"; onClicked: vault.setLockMinutes(Math.min(120, vault.lockMinutes + 1)) }
            }

            Text {
                text: "设为 0 表示不自动锁定；按下 Win+L 等会立即锁定（在锁屏时处理）。"
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

            SectionTitle { text: "漫画" }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    text: "显示隐藏漫画"
                    color: Style.text
                    font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                Switch {
                    checked: comic.showHiddenComics
                    onToggled: comic.setShowHiddenComics(checked)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    text: "显示隐藏章节"
                    color: Style.text
                    font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                Switch {
                    checked: comic.showHiddenChapters
                    onToggled: comic.setShowHiddenChapters(checked)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    text: "显示隐藏图片"
                    color: Style.text
                    font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                Switch {
                    checked: comic.showHiddenPages
                    onToggled: comic.setShowHiddenPages(checked)
                }
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

            SectionTitle { text: "修改口令" }

            PinField {
                id: oldPwd
                Layout.fillWidth: true
            }
            PinField {
                id: newPwd
                Layout.fillWidth: true
            }
            PinField {
                id: newPwd2
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                FlatButton {
                    label: "更新口令"
                    primary: true
                    onClicked: {
                        if (newPwd.text !== newPwd2.text) {
                            vault.setNoticeExternally("两次输入的新口令不一致")
                            return
                        }
                        if (vault.changePassword(oldPwd.text, newPwd.text)) {
                            oldPwd.text = ""
                            newPwd.text = ""
                            newPwd2.text = ""
                        }
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

            SectionTitle { text: "存储" }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    text: "私有根目录"
                    color: Style.text
                    font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                FlatButton {
                    label: "选择目录"
                    onClicked: privateRootDialog.open()
                }
            }

            Text {
                Layout.fillWidth: true
                text: vault.privateRoot.length > 0 ? vault.privateRoot : "未配置"
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: vault.privateRoot.length > 0
                text: "导入目录：" + vault.importRoot
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: vault.privateRoot.length > 0
                text: "导出目录：" + vault.exportRoot + "（图片 / 视频 / 文档 / 漫画）"
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: "首次配置会创建 导入/图片、导入/视频、导入/文档、导入/漫画 四个私密子目录，以及 导出 下的四个模块子目录。旧版根目录内容会自动迁入 导入。"
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
                lineHeight: 1.3
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

            SectionTitle { text: "索引与维护" }

            Text {
                Layout.fillWidth: true
                text: "库目录：\n" + vault.libraryPath
                color: Style.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                FlatButton {
                    label: "备份索引"
                    onClicked: backupDialog.open()
                }
                FlatButton {
                    label: "从目录重建索引"
                    onClicked: reindexDialog.open()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                FlatButton {
                    label: "完整性检查"
                    onClicked: {
                        vault.startIntegrityCheck()
                        sheet.close()
                    }
                }
                FlatButton {
                    label: "清理缩略图缓存"
                    onClicked: {
                        vault.clearThumbnailCache()
                        sheet.close()
                    }
                }
                Item { Layout.fillWidth: true }
                FlatButton {
                    label: "锁定"
                    danger: true
                    onClicked: {
                        sheet.close()
                        vault.lock()
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Style.border }

            Text {
                Layout.fillWidth: true
                text: "关于：私密相册 0.1\n本程序用“改名 + 改后缀”做可见性隔离，"
                      + "不是机密性保护。文件内容仍是明文，任何人拿到这些文件都能直接打开。"
                color: Style.textFaint
                font.pixelSize: 11
                lineHeight: 1.35
                wrapMode: Text.Wrap
            }
        }
        }
    }

    FolderDialog {
        id: backupDialog
        title: "选择索引备份目录"
        onAccepted: vault.backupIndex(selectedFolder)
    }

    FolderDialog {
        id: reindexDialog
        title: "选择要扫描私密文件的目录"
        onAccepted: {
            const n = vault.reindexDirectory(selectedFolder.toString())
            if (n >= 0)
                sheet.close()
        }
    }

    FolderDialog {
        id: privateRootDialog
        title: "选择私有根目录"
        onAccepted: {
            if (vault.configurePrivateRoot(selectedFolder))
                sheet.close()
        }
    }
}
