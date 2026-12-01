import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "js/style.js" as Style

Item {
    id: page
    objectName: "libraryPage"

    signal openViewer(int id, int type)

    property var pendingFiles: []
    property int pendingRenameId: -1
    // 重命名只编辑基名，原后缀留在这里，提交时拼回去
    property string renameSuffix: ""
    property bool comicMode: false

    // 拖拽排序：拖哪个、落到哪一行、跟随鼠标的小标签位置
    property int dragFrom: -1
    property int dragTarget: -1
    property string dragName: ""
    property real dragX: 0
    property real dragY: 0

    function startRowDrag(index, name, px, py) {
        page.dragFrom = index
        page.dragTarget = index
        page.dragName = name
        page.dragX = px
        page.dragY = py
    }

    function updateRowDrag(target, px, py) {
        if (page.dragFrom < 0)
            return
        if (target >= 0)
            page.dragTarget = target
        page.dragX = px
        page.dragY = py
    }

    function finishRowDrag() {
        if (page.dragFrom >= 0 && page.dragTarget >= 0 && page.dragFrom !== page.dragTarget)
            vault.reorderRow(page.dragFrom, page.dragTarget)
        page.clearRowDrag()
    }

    function clearRowDrag() {
        page.dragFrom = -1
        page.dragTarget = -1
        page.dragName = ""
    }

    // 鼠标落在网格的哪一格（不依赖 indexAt 的版本差异，直接按格子尺寸算）
    function gridIndexAt(view, item, mx, my, cellW, cellH) {
        const p = item.mapToItem(view, mx, my)
        const cols = Math.max(1, Math.floor(view.width / cellW))
        const col = Math.max(0, Math.min(cols - 1, Math.floor((p.x + view.contentX) / cellW)))
        const row = Math.max(0, Math.floor((p.y + view.contentY) / cellH))
        return Math.min(view.count - 1, row * cols + col)
    }

    function listIndexAt(view, item, mx, my, rowH, gap) {
        const p = item.mapToItem(view, mx, my)
        const row = Math.max(0, Math.floor((p.y + view.contentY) / (rowH + gap)))
        return Math.min(view.count - 1, row)
    }

    // 提交重命名：输入框里只有基名，这里把原后缀拼回去
    function commitRename() {
        let base = renameField.text ? renameField.text.trim() : ""
        if (base.length === 0)
            return false
        const suffix = page.renameSuffix
        if (suffix.length > 0 && !base.endsWith(suffix))
            base += suffix
        return vault.renameRecord(page.pendingRenameId, base)
    }

    // 待确认接收弹窗里展示文件大小
    function humanSize(bytes) {
        if (bytes >= 1073741824)
            return (bytes / 1073741824).toFixed(2) + " GB"
        if (bytes >= 1048576)
            return (bytes / 1048576).toFixed(1) + " MB"
        if (bytes >= 1024)
            return (bytes / 1024).toFixed(0) + " KB"
        return bytes + " B"
    }

    // ---------------------------------------------------------------- 基础控件

    component PillButton: Rectangle {
        id: btn
        property string label: ""
        property bool primary: false
        property bool danger: false
        property bool usable: true
        signal clicked()

        implicitWidth: Math.max(64, btnLabel.implicitWidth + 26)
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
            id: btnLabel
            anchors.centerIn: parent
            text: btn.label
            font.pixelSize: 13
            color: primary ? "#ffffff" : (danger ? Style.danger : Style.text)
        }

        MouseArea {
            id: btnMouse
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: if (btn.usable) btn.clicked()
        }
    }

    component TabItem: Rectangle {
        id: tab
        property string label: ""
        property int count: 0
        property bool active: false
        signal clicked()

        implicitWidth: tabText.implicitWidth + 46
        implicitHeight: 32
        radius: Style.radiusSmall
        color: active ? Style.surfaceAlt : (tabMouse.containsMouse ? "#1b1f27" : "transparent")

        Text {
            id: tabText
            anchors.centerIn: parent
            text: tab.count > 0 ? tab.label + "  " + tab.count : tab.label
            color: tab.active ? Style.text : Style.textDim
            font.pixelSize: 13
            font.bold: tab.active
        }

        Rectangle {
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            width: tab.active ? parent.width - 16 : 0
            height: 2
            radius: 1
            color: Style.accent
            visible: tab.active
        }

        MouseArea {
            id: tabMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: tab.clicked()
        }
    }

    component IconButton: Rectangle {
        id: iconBtn
        property string glyph: ""
        property bool usable: true
        signal clicked()

        implicitWidth: 32
        implicitHeight: 32
        radius: Style.radiusSmall
        color: iconMouse.containsMouse ? Style.surfaceHover : Style.surfaceAlt
        border.width: 1
        border.color: Style.border
        opacity: usable ? 1 : 0.4

        Text {
            anchors.centerIn: parent
            text: iconBtn.glyph
            color: Style.text
            font.pixelSize: 15
        }

        MouseArea {
            id: iconMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: if (iconBtn.usable) iconBtn.clicked()
        }
    }

    // ---------------------------------------------------------------- 背景

    Rectangle {
        anchors.fill: parent
        color: Style.bg
    }

    // ---------------------------------------------------------------- 主体

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Style.pagePadding
        spacing: 10

        // 顶部
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Label {
                text: "私密相册"
                color: Style.text
                font.pixelSize: 20
                font.bold: true
                Layout.rightMargin: 12
            }

            TabItem {
                label: "图片"
                count: vault.counts.image
                active: !page.comicMode && !vault.trashMode && vault.currentType === vault.TypeImage
                onClicked: {
                    page.comicMode = false
                    vault.switchType(vault.TypeImage)
                }
            }
            TabItem {
                label: "视频"
                count: vault.counts.video
                active: !page.comicMode && !vault.trashMode && vault.currentType === vault.TypeVideo
                onClicked: {
                    page.comicMode = false
                    vault.switchType(vault.TypeVideo)
                }
            }
            TabItem {
                label: "文档"
                count: vault.counts.doc
                active: !page.comicMode && !vault.trashMode && vault.currentType === vault.TypeDoc
                onClicked: {
                    page.comicMode = false
                    vault.switchType(vault.TypeDoc)
                }
            }
            TabItem {
                label: "回收站"
                count: vault.counts.trash
                active: !page.comicMode && vault.trashMode
                onClicked: {
                    page.comicMode = false
                    if (vault.trashMode)
                        vault.closeTrash()
                    else
                        vault.openTrash()
                }
            }
            TabItem {
                label: "漫画"
                count: comic.comics.length
                active: page.comicMode
                onClicked: {
                    if (vault.editMode)
                        vault.exitEditMode()
                    page.comicMode = true
                }
            }

            Item { Layout.fillWidth: true }

            // P0-8：PC 端的同步入口，配对码/连接状态都在这里
            PillButton {
                label: "设备同步"
                usable: typeof deviceSync !== "undefined"
                onClicked: deviceSyncDialog.open()
            }
            PillButton {
                visible: !page.comicMode
                label: "导入文件"
                primary: true
                usable: !vault.trashMode && !vault.busy
                onClicked: fileDialog.open()
            }
            IconButton {
                visible: !page.comicMode
                glyph: "▤"
                usable: !vault.trashMode && !vault.busy
                onClicked: folderDialog.open()
            }
            IconButton {
                visible: !page.comicMode
                glyph: vault.displayMode === 0 ? "☰" : "▦"
                onClicked: vault.toggleDisplayMode()
            }
            IconButton {
                glyph: "⚙"
                onClicked: settingsSheet.open()
            }
        }

        // 状态行
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                text: vault.statusText
                color: Style.textDim
                font.pixelSize: 12
            }

            Label {
                visible: vault.trashMode && !vault.editMode
                text: "回收站里的文件仍在原目录，只是被隐藏"
                color: Style.textFaint
                font.pixelSize: 12
            }

            // 跨端同步状态：未连接时显示本机配对码，方便手机端输入
            Label {
                visible: typeof deviceSync !== "undefined"
                text: typeof deviceSync === "undefined" ? ""
                      : deviceSync.peerConnected
                        ? "手机已连接：" + deviceSync.peerName
                        : "手机未连接 · 配对码 " + deviceSync.pairingCode
                color: typeof deviceSync !== "undefined" && deviceSync.peerConnected
                       ? Style.accent : Style.textFaint
                font.pixelSize: 12
            }

            // P0-8：发送进度（成功后由提示条提示结果，这里只显示进行中）
            Label {
                visible: typeof deviceSync !== "undefined" && deviceSync.sendActive
                text: typeof deviceSync === "undefined" ? "" : deviceSync.sendStatus
                color: Style.warning
                font.pixelSize: 12
            }

            Item { Layout.fillWidth: true }

            PillButton {
                visible: vault.trashMode && !vault.editMode
                label: "清空回收站"
                danger: true
                usable: vault.counts.trash > 0
                onClicked: vault.purgeAllTrash()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Style.border
        }

        // 内容区
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 4

            GridView {
                id: grid
                anchors.fill: parent
                visible: !page.comicMode && vault.displayMode === 0
                         && (vault.trashMode || vault.currentType !== vault.TypeDoc) && count > 0
                clip: true
                cellWidth: Style.gridCell + Style.gridGap
                cellHeight: Style.gridCell + Style.gridGap
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                model: vault.files

                delegate: Rectangle {
                    id: tile
                    required property int index
                    required property int id
                    required property string name
                    required property int type
                    required property string thumbUrl
                    required property bool checked
                    required property bool missing
                    required property int duration
                    required property string sizeText
                    required property bool isAudio

                    width: Style.gridCell
                    height: Style.gridCell
                    x: 6
                    y: 6
                    radius: Style.radius
                    color: hover.hovered && !checked ? Style.surfaceAlt : Style.surface
                    border.width: checked || (page.dragTarget === tile.index && page.dragFrom >= 0) ? 2 : 1
                    border.color: checked ? Style.accent
                                  : (page.dragTarget === tile.index && page.dragFrom >= 0 ? Style.warning : Style.border)

                    HoverHandler { id: hover }

                    Image {
                        anchors.fill: parent
                        anchors.margins: 6
                        anchors.bottomMargin: 34
                        source: tile.thumbUrl
                        visible: tile.thumbUrl !== "" && status === Image.Ready
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: true
                        sourceSize.width: Style.thumbSide
                        sourceSize.height: Style.thumbSide
                    }

                    Text {
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: -14
                        visible: tile.thumbUrl === ""
                        text: tile.isAudio ? "♫" : Style.typeGlyph(tile.type)
                        font.pixelSize: 40
                        color: Style.typeColor(tile.type)
                        opacity: 0.75
                    }

                    Label {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.bottomMargin: 8
                        text: tile.name
                        color: Style.text
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                    }

                    // 视频时长角标
                    Rectangle {
                        visible: tile.type === vault.TypeVideo && tile.duration > 0
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 8
                        width: durText.implicitWidth + 12
                        height: 20
                        radius: 6
                        color: "#c0000000"
                        Text {
                            id: durText
                            anchors.centerIn: parent
                            text: Style.durationText(tile.duration)
                            color: "#ffffff"
                            font.pixelSize: 11
                        }
                    }

                    // 离线标记
                    Rectangle {
                        visible: tile.missing
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.margins: 8
                        width: missText.implicitWidth + 12
                        height: 20
                        radius: 6
                        color: "#c0701010"
                        Text {
                            id: missText
                            anchors.centerIn: parent
                            text: "离线"
                            color: Style.warning
                            font.pixelSize: 11
                        }
                    }

                    // 选中圈
                    Rectangle {
                        visible: vault.editMode
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 8
                        width: 20
                        height: 20
                        radius: 10
                        color: tile.checked ? Style.accent : "#99000000"
                        border.width: 1
                        border.color: tile.checked ? Style.accent : Style.textFaint
                        Text {
                            anchors.centerIn: parent
                            text: "✓"
                            visible: tile.checked
                            color: "#ffffff"
                            font.pixelSize: 12
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (vault.editMode)
                                vault.toggleSelect(tile.id)
                            else
                                page.openViewer(tile.id, tile.type)
                        }
                        onPressAndHold: {
                            if (!vault.editMode)
                                vault.enterEditMode()
                        }
                    }

                    // 拖拽手柄：按住它上下/左右拖，松手才写入顺序
                    Rectangle {
                        width: 26
                        height: 22
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.margins: 4
                        radius: 5
                        color: dragHandleArea.pressed ? Style.accent : "#bb111820"
                        opacity: dragHandleArea.pressed || hover.hovered ? 1 : 0.55
                        z: 3

                        Text {
                            anchors.centerIn: parent
                            text: "≡"
                            color: "#ffffff"
                            font.pixelSize: 13
                        }

                        MouseArea {
                            id: dragHandleArea
                            anchors.fill: parent
                            cursorShape: Qt.OpenHandCursor
                            preventStealing: true
                            onPressed: {
                                const p = mapToItem(page, mouseX, mouseY)
                                page.startRowDrag(tile.index, tile.name, p.x, p.y)
                            }
                            onPositionChanged: {
                                if (page.dragFrom < 0)
                                    return
                                const target = page.gridIndexAt(grid, dragHandleArea, mouseX, mouseY,
                                                                 grid.cellWidth, grid.cellHeight)
                                const p = mapToItem(page, mouseX, mouseY)
                                page.updateRowDrag(target, p.x, p.y)
                            }
                            onReleased: page.finishRowDrag()
                            onCanceled: page.clearRowDrag()
                        }
                    }
                }
            }

            // 列表模式（文本类型强制用列表）
            ListView {
                id: list
                anchors.fill: parent
                visible: !page.comicMode
                         && (vault.displayMode === 1
                             || (!vault.trashMode && vault.currentType === vault.TypeDoc))
                         && count > 0
                clip: true
                spacing: 6
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                model: vault.files

                delegate: Rectangle {
                    id: row
                    required property int index
                    required property int id
                    required property string name
                    required property int type
                    required property string thumbUrl
                    required property bool checked
                    required property bool missing
                    required property string sizeText
                    required property string timeText
                    required property int duration
                    required property int videoWidth
                    required property int videoHeight
                    required property bool isAudio

                    width: list.width
                    height: 62
                    radius: Style.radiusSmall
                    color: rowHover.hovered && !checked ? Style.surfaceAlt : Style.surface
                    border.width: checked || (page.dragTarget === row.index && page.dragFrom >= 0) ? 2 : 1
                    border.color: checked ? Style.accent
                                  : (page.dragTarget === row.index && page.dragFrom >= 0 ? Style.warning : Style.border)

                    HoverHandler { id: rowHover }

                    Rectangle {
                        id: rowThumb
                        anchors.left: parent.left
                        anchors.leftMargin: 30
                        anchors.verticalCenter: parent.verticalCenter
                        width: 46
                        height: 46
                        radius: 6
                        color: Style.surfaceAlt

                        Image {
                            anchors.fill: parent
                            anchors.margins: 2
                            source: row.thumbUrl
                            visible: row.thumbUrl !== ""
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            cache: true
                            sourceSize.width: 128
                            sourceSize.height: 128
                        }

                        Text {
                            anchors.centerIn: parent
                            visible: row.thumbUrl === ""
                            text: row.isAudio ? "♫" : Style.typeGlyph(row.type)
                            font.pixelSize: 20
                            color: Style.typeColor(row.type)
                        }
                    }

                    Column {
                        anchors.left: rowThumb.right
                        anchors.leftMargin: 10
                        anchors.right: rowMeta.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 3

                        Text {
                            width: parent.width
                            text: row.name
                            color: Style.text
                            font.pixelSize: 13
                            elide: Text.ElideMiddle
                        }

                        Text {
                            width: parent.width
                            // 视频行额外带上分辨率和时长：600×336 · 03:52
                            text: {
                                var parts = [row.sizeText]
                                if (row.type === vault.TypeVideo) {
                                    if (!row.isAudio && row.videoWidth > 0 && row.videoHeight > 0)
                                        parts.push(row.videoWidth + "×" + row.videoHeight)
                                    if (row.duration > 0)
                                        parts.push(Style.durationText(row.duration))
                                }
                                parts.push(row.timeText)
                                return parts.join("   ·   ")
                            }
                            color: Style.textFaint
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }

                    Row {
                        id: rowMeta
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 10

                        Text {
                            visible: row.missing
                            text: "离线"
                            color: Style.warning
                            font.pixelSize: 11
                        }

                        Rectangle {
                            visible: vault.editMode
                            width: 20
                            height: 20
                            radius: 10
                            color: row.checked ? Style.accent : "transparent"
                            border.width: 1
                            border.color: row.checked ? Style.accent : Style.textFaint
                            Text {
                                anchors.centerIn: parent
                                text: "✓"
                                visible: row.checked
                                color: "#ffffff"
                                font.pixelSize: 12
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (vault.editMode)
                                vault.toggleSelect(row.id)
                            else
                                page.openViewer(row.id, row.type)
                        }
                        onPressAndHold: {
                            if (!vault.editMode)
                                vault.enterEditMode()
                        }
                    }

                    // 拖拽手柄（列表模式下拖整行上下调整顺序）
                    Rectangle {
                        width: 22
                        height: row.height - 8
                        anchors.left: parent.left
                        anchors.leftMargin: 3
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 5
                        color: rowDragArea.pressed ? Style.accent : "#99111820"
                        opacity: rowDragArea.pressed || rowHover.hovered ? 1 : 0.5
                        z: 3

                        Text {
                            anchors.centerIn: parent
                            text: "≡"
                            color: "#ffffff"
                            font.pixelSize: 13
                        }

                        MouseArea {
                            id: rowDragArea
                            anchors.fill: parent
                            cursorShape: Qt.OpenHandCursor
                            preventStealing: true
                            onPressed: {
                                const p = mapToItem(page, mouseX, mouseY)
                                page.startRowDrag(row.index, row.name, p.x, p.y)
                            }
                            onPositionChanged: {
                                if (page.dragFrom < 0)
                                    return
                                const target = page.listIndexAt(list, rowDragArea, mouseX, mouseY,
                                                                  row.height, list.spacing)
                                const p = mapToItem(page, mouseX, mouseY)
                                page.updateRowDrag(target, p.x, p.y)
                            }
                            onReleased: page.finishRowDrag()
                            onCanceled: page.clearRowDrag()
                        }
                    }
                }
            }

            // 空态
            Column {
                anchors.centerIn: parent
                spacing: 8
                visible: !page.comicMode && grid.count === 0 && list.count === 0 && !vault.busy

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: vault.trashMode ? "回收站是空的" : "这里还没有内容"
                    color: Style.textDim
                    font.pixelSize: 15
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: vault.trashMode ? "" : "把文件拖到窗口里，或点右上角“导入文件”"
                    color: Style.textFaint
                    font.pixelSize: 12
                }
            }

            DropArea {
                anchors.fill: parent
                enabled: !page.comicMode
                onDropped: function (drop) {
                    if (vault.trashMode)
                        return
                    const files = []
                    for (let i = 0; i < drop.urls.length; ++i)
                        files.push(drop.urls[i].toString())
                    page.tryImport(files)
                }
            }

            ComicPage {
                anchors.fill: parent
                visible: page.comicMode
            }
        }
    }

    // ---------------------------------------------------------------- 批量操作条

    Rectangle {
        id: actionBar
        visible: vault.editMode
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        height: 56
        width: actionRow.implicitWidth + 28
        radius: 14
        color: "#f21b1f27"
        border.width: 1
        border.color: Style.border

        RowLayout {
            id: actionRow
            anchors.centerIn: parent
            spacing: 8

            Label {
                text: "已选 " + vault.selectedCount
                color: Style.textDim
                font.pixelSize: 12
                Layout.rightMargin: 6
            }

            PillButton {
                visible: !vault.trashMode && vault.selectedCount === 1
                label: "重命名"
                usable: true
                onClicked: {
                    page.pendingRenameId = vault.singleSelectedId()
                    const info = vault.recordInfo(page.pendingRenameId)
                    const full = info.name ? info.name : ""
                    const dot = full.lastIndexOf(".")
                    page.renameSuffix = dot > 0 ? full.slice(dot) : ""
                    renameField.text = dot > 0 ? full.slice(0, dot) : full
                    renameDialog.open()
                    renameField.forceActiveFocus()
                    renameField.selectAll()
                }
            }

            PillButton {
                // 单选直接发；多选则整批入队，电脑端一个接一个地发
                visible: !vault.trashMode && vault.selectedCount >= 1
                label: vault.selectedCount > 1 ? "发送到手机 (" + vault.selectedCount + ")" : "发送到手机"
                usable: typeof deviceSync !== "undefined" && deviceSync.peerConnected
                onClicked: {
                    if (vault.selectedCount === 1) {
                        const info = vault.recordInfo(vault.singleSelectedId())
                        deviceSync.sendFile(info.path, info.name, info.type)
                        return
                    }
                    const items = vault.selectedSendItems()
                    if (items.length === 0) {
                        vault.setNoticeExternally("选中的文件都不可用")
                        return
                    }
                    const queued = deviceSync.sendFiles(items)
                    if (queued > 0)
                        vault.setNoticeExternally("已加入发送队列：" + queued + " 个")
                }
            }

            PillButton {
                // 移到最前：选中的按列表顺序排到第一位，顺序存在本机设置里
                visible: !vault.trashMode && vault.selectedCount >= 1
                label: "移到最前"
                usable: vault.selectedCount > 0
                onClicked: vault.moveSelectedToFront()
            }

            PillButton {
                visible: !vault.trashMode
                label: "导出"
                usable: vault.selectedCount > 0
                onClicked: vault.restoreSelected()
            }

            PillButton {
                visible: !vault.trashMode
                label: "移入回收站"
                danger: true
                usable: vault.selectedCount > 0
                onClicked: vault.trashSelected()
            }

            PillButton {
                visible: vault.trashMode
                label: "恢复"
                usable: vault.selectedCount > 0
                onClicked: vault.restoreFromTrashSelected()
            }

            PillButton {
                visible: vault.trashMode
                label: "彻底删除"
                danger: true
                usable: vault.selectedCount > 0
                onClicked: vault.purgeSelected()
            }

            PillButton {
                label: "全选"
                usable: vault.files.rowCount() > 0
                onClicked: vault.selectAll()
            }

            PillButton {
                label: "完成"
                onClicked: vault.exitEditMode()
            }
        }
    }

    // ---------------------------------------------------------------- 进度遮罩

    Rectangle {
        anchors.fill: parent
        visible: vault.busy
        color: "#cc0e1014"

        Column {
            anchors.centerIn: parent
            spacing: 14
            width: 360

            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: vault.progressText.length > 0 ? vault.progressText : "正在处理…"
                color: Style.text
                font.pixelSize: 14
            }

            ProgressBar {
                width: parent.width
                height: 8
                from: 0
                to: 100
                value: vault.progress
            }
        }
    }

    // ---------------------------------------------------------------- 提示条

    Rectangle {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: actionBar.visible ? actionBar.top : parent.bottom
        anchors.bottomMargin: 16
        width: toastText.implicitWidth + 32
        height: 40
        radius: 10
        color: "#f2232833"
        border.width: 1
        border.color: Style.border
        opacity: 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 160 } }

        Text {
            id: toastText
            anchors.centerIn: parent
            color: Style.text
            font.pixelSize: 13
        }

        Timer {
            id: toastTimer
            interval: 3600
            onTriggered: {
                toast.opacity = 0
                vault.clearNotice()
            }
        }
    }

    Connections {
        target: vault
        function onNoticeChanged() {
            if (vault.notice.length === 0)
                return
            toastText.text = vault.notice
            toast.opacity = 1
            toastTimer.restart()
        }
    }

    // ---------------------------------------------------------------- 对话框

    // P0-8：PC 端「设备同步」面板——配对码要在这里一眼能看到
    Dialog {
        id: deviceSyncDialog
        modal: true
        title: "跨端同步"
        width: 440
        anchors.centerIn: parent

        background: Rectangle { color: Style.surface; radius: Style.radius; border.width: 1; border.color: Style.border }

        contentItem: ColumnLayout {
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: "手机配对码"
                color: Style.textDim
                font.pixelSize: 12
            }

            Rectangle {
                Layout.fillWidth: true
                height: 64
                radius: Style.radiusSmall
                color: Style.surfaceAlt
                border.width: 1
                border.color: Style.border

                Text {
                    anchors.centerIn: parent
                    text: typeof deviceSync === "undefined" ? "------" : deviceSync.pairingCode
                    color: Style.accent
                    font.pixelSize: 30
                    font.letterSpacing: 6
                    font.family: "Consolas"
                }
            }

            Label {
                Layout.fillWidth: true
                text: "手机 App 打开「跨端同步」→「搜索电脑」选中本机，或直接输入上面的 6 位配对码。只需配对一次，之后会自动重连。"
                color: Style.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                text: typeof deviceSync === "undefined" ? ""
                      : deviceSync.peerConnected
                        ? "已连接：" + deviceSync.peerName
                        : (deviceSync.listening ? "等待手机连接…" : "同步服务未启动（端口可能被占用）")
                color: typeof deviceSync !== "undefined" && deviceSync.peerConnected
                       ? Style.accent : Style.textDim
                font.pixelSize: 13
            }

            Label {
                Layout.fillWidth: true
                text: typeof deviceSync === "undefined" ? ""
                      : "监听端口 51234 · 已配对设备 " + deviceSync.pairedPeerCount + " 台"
                color: Style.textFaint
                font.pixelSize: 11
            }

            // P0-10：手机批量发送时逐个点“接收”太麻烦，开这个就自动收
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                PillButton {
                    label: (typeof deviceSync !== "undefined" && deviceSync.autoAccept)
                           ? "自动接收：开" : "自动接收：关"
                    primary: typeof deviceSync !== "undefined" && deviceSync.autoAccept
                    onClicked: {
                        if (typeof deviceSync !== "undefined")
                            deviceSync.autoAccept = !deviceSync.autoAccept
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: "开启后手机发来的文件不再逐个弹窗确认"
                    color: Style.textFaint
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PillButton {
                    label: "关闭"
                    primary: true
                    onClicked: deviceSyncDialog.close()
                }
            }
        }
    }

    // P0-8：手机发来文件后必须由用户确认；30 秒不点，服务端会自动拒绝
    Connections {
        target: typeof deviceSync !== "undefined" ? deviceSync : null
        function onIncomingOfferChanged() {
            if (typeof deviceSync !== "undefined" && deviceSync.incomingOfferPending)
                incomingDialog.open()
            else
                incomingDialog.close()
        }
    }

    Dialog {
        id: incomingDialog
        modal: true
        title: "手机想发送文件"
        width: 440
        anchors.centerIn: parent
        closePolicy: Popup.NoAutoClose

        background: Rectangle { color: Style.surface; radius: Style.radius; border.width: 1; border.color: Style.border }

        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: (typeof deviceSync === "undefined" ? "" : deviceSync.incomingOfferSource)
                      + " 发送：" + (typeof deviceSync === "undefined" ? "" : deviceSync.incomingOfferName)
                      + "\n大小：" + (typeof deviceSync === "undefined"
                                     ? "" : page.humanSize(deviceSync.incomingOfferSize))
                color: Style.text
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: "30 秒内不操作将自动拒绝。"
                color: Style.textFaint
                font.pixelSize: 11
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PillButton {
                    label: "拒绝"
                    onClicked: {
                        if (typeof deviceSync !== "undefined")
                            deviceSync.rejectIncoming()
                    }
                }
                PillButton {
                    label: "接收"
                    primary: true
                    onClicked: {
                        if (typeof deviceSync !== "undefined")
                            deviceSync.acceptIncoming()
                    }
                }
            }
        }
    }

    FileDialog {
        id: fileDialog
        title: "选择要导入的文件"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["支持的媒体与文档 (*.jpg *.jpeg *.png *.gif *.bmp *.webp *.svg *.mp4 *.mkv *.mov *.avi *.webm *.mp3 *.m4a *.aac *.flac *.wav *.ogg *.opus *.amr *.wma *.aiff *.aif *.ape *.mid *.midi *.txt *.md *.pdf *.log *.csv *.json)", "所有文件 (*)"]
        onAccepted: {
            const files = []
            for (let i = 0; i < selectedFiles.length; ++i)
                files.push(selectedFiles[i].toString())
            page.tryImport(files)
        }
    }

    FolderDialog {
        id: folderDialog
        title: "选择要导入的文件夹"
        onAccepted: page.tryImport([selectedFolder.toString()])
    }

    Dialog {
        id: syncDialog
        modal: true
        title: "这些目录在同步盘里"
        width: 460
        anchors.centerIn: parent

        background: Rectangle { color: Style.surface; radius: Style.radius; border.width: 1; border.color: Style.border }

        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: "导入会重命名文件，同步客户端会把它当成“删除 + 新增”上传到云端。"
                color: Style.text
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            Label {
                id: syncList
                Layout.fillWidth: true
                color: Style.warning
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PillButton {
                    label: "取消"
                    onClicked: {
                        page.pendingFiles = []
                        syncDialog.close()
                    }
                }
                PillButton {
                    label: "继续导入"
                    danger: true
                    onClicked: {
                        const files = page.pendingFiles
                        page.pendingFiles = []
                        syncDialog.close()
                        vault.importPaths(files)
                    }
                }
            }
        }
    }

    Dialog {
        id: resultDialog
        modal: true
        title: "导入结果"
        width: 480
        anchors.centerIn: parent

        background: Rectangle { color: Style.surface; radius: Style.radius; border.width: 1; border.color: Style.border }

        contentItem: ColumnLayout {
            spacing: 10
            Label {
                id: resultSummary
                Layout.fillWidth: true
                color: Style.text
                font.pixelSize: 13
            }
            Flickable {
                Layout.fillWidth: true
                height: Math.min(240, resultDetail.implicitHeight)
                clip: true
                contentHeight: resultDetail.implicitHeight
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                Text {
                    id: resultDetail
                    width: parent.width
                    color: Style.textDim
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    lineHeight: 1.3
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PillButton { label: "知道了"; primary: true; onClicked: resultDialog.close() }
            }
        }
    }

    Dialog {
        id: renameDialog
        modal: true
        title: "重命名"
        width: 420
        anchors.centerIn: parent

        background: Rectangle { color: Style.surface; radius: Style.radius; border.width: 1; border.color: Style.border }

        contentItem: ColumnLayout {
            spacing: 8
            Label {
                text: "只改显示名，磁盘上的文件名不会变"
                color: Style.textFaint
                font.pixelSize: 11
            }
            TextField {
                id: renameField
                Layout.fillWidth: true
                color: Style.text
                font.pixelSize: 14
                leftPadding: 10
                rightPadding: 10
                topPadding: 8
                bottomPadding: 8
                background: Rectangle {
                    color: Style.surfaceAlt
                    radius: Style.radiusSmall
                    border.width: 1
                    border.color: renameField.activeFocus ? Style.accent : Style.border
                }
                onAccepted: {
                    if (page.commitRename())
                        vault.exitEditMode()
                    renameDialog.close()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PillButton { label: "取消"; onClicked: renameDialog.close() }
                PillButton {
                    label: "确定"
                    primary: true
                    onClicked: {
                        if (page.commitRename())
                            vault.exitEditMode()
                        renameDialog.close()
                    }
                }
            }
        }
    }

    Connections {
        target: vault
        function onImportFinished(okCount, failedCount) {
            resultSummary.text = "成功 " + okCount + " 个，失败 " + failedCount + " 个"
            const msgs = vault.lastImportResult.messages ? vault.lastImportResult.messages : []
            let detail = ""
            for (let i = 0; i < msgs.length; ++i)
                detail += (i > 0 ? "\n" : "") + msgs[i]
            resultDetail.text = detail
            if (failedCount > 0 || okCount === 0)
                resultDialog.open()
        }
    }

    // 设置面板
    SettingsSheet {
        id: settingsSheet
    }

    function tryImport(files) {
        if (!files || files.length === 0)
            return
        const syncs = vault.syncedDirsIn(files)
        if (syncs.length > 0) {
            page.pendingFiles = files
            let detail = ""
            for (let i = 0; i < syncs.length; ++i)
                detail += (i > 0 ? "\n" : "") + syncs[i]
            syncList.text = detail
            syncDialog.open()
            return
        }
        vault.importPaths(files)
    }

    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_Escape && vault.editMode) {
            vault.exitEditMode()
            event.accepted = true
        } else if (event.key === Qt.Key_Delete && vault.editMode && vault.selectedCount > 0) {
            if (vault.trashMode)
                vault.purgeSelected()
            else
                vault.trashSelected()
            event.accepted = true
        }
    }

    // 拖动时跟随鼠标的小标签（不改动真实条目位置，松手才落顺序）
    Rectangle {
        id: dragGhost
        visible: page.dragFrom >= 0
        x: Math.min(page.dragX + 14, page.width - width - 4)
        y: Math.min(page.dragY + 14, page.height - height - 4)
        width: ghostLabel.implicitWidth + 18
        height: 26
        radius: 8
        color: "#ee1f2733"
        border.width: 1
        border.color: Style.accent
        z: 1000

        Text {
            id: ghostLabel
            anchors.centerIn: parent
            text: page.dragName
            color: "#ffffff"
            font.pixelSize: 12
            elide: Text.ElideRight
            width: Math.min(implicitWidth, 220)
        }
    }

    focus: visible
}
