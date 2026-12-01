import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "js/style.js" as Style

Item {
    id: page

    property bool firstRun: !vault.initialized
    property int lockLeft: 0

    component PillButton: Rectangle {
        id: btn
        property string label: ""
        property bool primary: false
        property bool usable: true
        signal clicked()

        implicitWidth: Math.max(96, labelText.implicitWidth + 32)
        implicitHeight: 38
        radius: Style.radiusSmall
        color: !usable ? Style.surfaceAlt
               : primary ? (btnMouse.pressed ? "#3f7ce0" : Style.accent)
                         : (btnMouse.pressed ? Style.surfaceHover : Style.surfaceAlt)
        border.width: primary ? 0 : 1
        border.color: Style.border
        opacity: usable ? 1 : 0.45

        Text {
            id: labelText
            anchors.centerIn: parent
            text: btn.label
            color: btn.primary ? "#ffffff" : Style.text
            font.pixelSize: 14
        }

        MouseArea {
            id: btnMouse
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: if (btn.usable) btn.clicked()
        }
    }

    // 格子式口令输入：每格一位，输入过的格子显示圆点，一眼看出已经输了几位、还差几位
    component PinField: Item {
        id: pin

        property int slots: 6
        property int targetLength: 0
        property string placeholder: ""
        property alias text: pinInput.text
        signal accepted()
        // 每次输入变化 / 输入到目标位数时通知外层，用于“输满自动验证”
        signal edited()
        signal complete()

        implicitHeight: 50
        height: 50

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
                    radius: 8
                    color: "#F4F5F7"
                    border.width: 1
                    border.color: (pinInput.activeFocus
                                   && index === Math.min(pinInput.text.length, boxRow.cellCount - 1))
                                  ? Style.accent : "#DCDFE4"

                    Rectangle {
                        visible: index < pinInput.text.length
                        width: 9
                        height: 9
                        radius: 4.5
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
            // 口令通常是 6 位，超过 6 位时格子自动增加，最多 16 位
            maximumLength: 16
            onTextChanged: {
                pin.edited()
                if (pin.targetLength > 0 && text.length === pin.targetLength)
                    pin.complete()
            }
            onAccepted: pin.accepted()
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.IBeamCursor
            onClicked: pinInput.forceActiveFocus()
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Style.bg
    }

    // 顶部微弱光晕，避免纯黑一片
    Rectangle {
        width: 620
        height: 620
        radius: 310
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: -320
        color: Style.accent
        opacity: 0.05
    }

    ColumnLayout {
        anchors.centerIn: parent
        width: 380
        spacing: 14

        Label {
            text: "私密相册"
            color: Style.text
            font.pixelSize: 32
            font.bold: true
            Layout.alignment: Qt.AlignHCenter
        }

        Label {
            text: page.firstRun ? "首次使用，请设置一个进入口令" : "输入口令以解锁"
            color: Style.textDim
            font.pixelSize: 14
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: 10
        }

        PinField {
            id: pwdField
            Layout.fillWidth: true
            slots: 6
            // 已知口令位数时，输满立刻验证；未知时靠下面的“停止输入自动验证”兜底
            targetLength: page.firstRun ? 0 : vault.passwordLength
            onEdited: if (!page.firstRun) autoSubmit.restart()
            onComplete: if (!page.firstRun && vault.lockSecondsLeft <= 0) page.submit()
            onAccepted: page.submit()
        }

        PinField {
            id: pwdConfirm
            Layout.fillWidth: true
            visible: page.firstRun
            slots: 6
            onAccepted: page.submit()
        }

        // 输入停下来 1.2 秒就当作输完了：以前必须再点一下「解锁」才开始校验
        Timer {
            id: autoSubmit
            interval: 1200
            repeat: false
            onTriggered: {
                if (!page.firstRun && pwdField.text.length > 0 && vault.lockSecondsLeft <= 0)
                    page.submit()
            }
        }

        PillButton {
            Layout.fillWidth: true
            Layout.topMargin: 6
            label: page.firstRun ? "设置并进入" : "解 锁"
            primary: true
            usable: page.lockLeft <= 0
            onClicked: page.submit()
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 4
            text: vault.notice
            color: Style.danger
            font.pixelSize: 13
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            visible: text.length > 0
        }

        Label {
            Layout.fillWidth: true
            text: page.lockLeft > 0 ? "尝试过于频繁，%1 秒后再试".arg(page.lockLeft) : ""
            color: Style.warning
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            visible: page.lockLeft > 0
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 18
            text: "说明：本程序用改名与改后缀隐藏文件，不做加密。\n他人拿到这些文件仍可直接查看。"
            color: Style.textFaint
            font.pixelSize: 12
            lineHeight: 1.4
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
    }

    Timer {
        interval: 1000
        repeat: true
        running: !vault.unlocked
        onTriggered: page.lockLeft = vault.lockoutSecondsLeft()
    }

    function submit() {
        autoSubmit.stop()
        vault.clearNotice()
        if (page.firstRun) {
            const a = pwdField.text
            const b = pwdConfirm.text
            if (a.length === 0) {
                vault.setNoticeExternally("口令不能为空")
                return
            }
            if (a !== b) {
                vault.setNoticeExternally("两次输入不一致")
                return
            }
            vault.setupPassword(a)
        } else {
            if (pwdField.text.length === 0)
                return
            vault.unlock(pwdField.text)
        }
        pwdField.text = ""
        pwdConfirm.text = ""
    }

    Component.onCompleted: pwdField.focusInput()

    Keys.onEscapePressed: {
        pwdField.text = ""
        pwdConfirm.text = ""
    }
}
