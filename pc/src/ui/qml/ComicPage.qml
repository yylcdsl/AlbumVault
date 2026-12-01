import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "js/style.js" as Style

Item {
    id: page

    // 0 = 漫画网格，1 = 章节列表，2 = 阅读器
    property int mode: 0

    // 漫画网格拖拽排序（拖的是 m_comicData 下标，不是网格行号）
    property int dragFrom: -1
    property int dragTarget: -1
    property string dragName: ""
    property real dragX: 0
    property real dragY: 0

    function startComicDrag(index, title, px, py) {
        page.dragFrom = index
        page.dragTarget = index
        page.dragName = title
        page.dragX = px
        page.dragY = py
    }

    function updateComicDrag(target, px, py) {
        if (page.dragFrom < 0)
            return
        if (target >= 0)
            page.dragTarget = target
        page.dragX = px
        page.dragY = py
    }

    function finishComicDrag() {
        if (page.dragFrom >= 0 && page.dragTarget >= 0 && page.dragFrom !== page.dragTarget)
            comic.reorderComic(page.dragFrom, page.dragTarget)
        page.clearComicDrag()
    }

    function clearComicDrag() {
        page.dragFrom = -1
        page.dragTarget = -1
        page.dragName = ""
    }

    // 鼠标落在哪一格（按格子尺寸直接算，不依赖 indexAt）
    function gridRowAt(view, item, mx, my, cellW, cellH) {
        const p = item.mapToItem(view, mx, my)
        const cols = Math.max(1, Math.floor(view.width / cellW))
        const col = Math.max(0, Math.min(cols - 1, Math.floor((p.x + view.contentX) / cellW)))
        const row = Math.max(0, Math.floor((p.y + view.contentY) / cellH))
        return Math.min(view.count - 1, row * cols + col)
    }

    // 阅读器多选模式：选中页的 rawIndex 集合（章节 pages 数组下标，跨刷新稳定）
    property bool selectMode: false
    property var selectedPages: []

    // 章节多选发送：勾选若干章发给手机（手机端按“合并”导入，不动其他章节）
    property bool chapterSelectMode: false
    property var selectedChapters: []

    function isChapterSelected(rawIndex) { return selectedChapters.indexOf(rawIndex) >= 0 }

    function toggleChapterSelection(rawIndex) {
        var arr = selectedChapters.slice()
        var i = arr.indexOf(rawIndex)
        if (i >= 0) arr.splice(i, 1)
        else arr.push(rawIndex)
        selectedChapters = arr
    }

    function selectAllChapters() {
        var arr = []
        for (var i = 0; i < comic.chapters.length; ++i)
            arr.push(comic.chapters[i].rawIndex)
        selectedChapters = arr
    }

    function clearChapterSelection() {
        selectedChapters = []
        chapterSelectMode = false
    }

    // 漫画多选发送：勾选若干部批量发到手机（不是整库），手机只确认一次
    property bool comicSelectMode: false
    property var selectedComics: []

    function isComicSelected(index) { return selectedComics.indexOf(index) >= 0 }

    function toggleComicSelection(index) {
        var arr = selectedComics.slice()
        var i = arr.indexOf(index)
        if (i >= 0) arr.splice(i, 1)
        else arr.push(index)
        selectedComics = arr
    }

    function enterComicSelectMode(index) {
        comicSelectMode = true
        if (index !== undefined && index >= 0 && selectedComics.indexOf(index) < 0)
            selectedComics = selectedComics.concat([index])
    }

    function selectAllComics() {
        var arr = []
        for (var i = 0; i < comic.comics.length; ++i)
            arr.push(comic.comics[i].index)
        selectedComics = arr
    }

    function clearComicSelection() {
        selectedComics = []
        comicSelectMode = false
    }

    function sendSelectedComics() {
        if (selectedComics.length === 0)
            return
        comic.syncComics(selectedComics)
        clearComicSelection()
    }

    // 删除整部漫画的待确认状态
    property int pendingDeleteIndex: -1
    property string pendingDeleteTitle: ""

    function requestDeleteComic(index) {
        if (index < 0 || index >= comic.comics.length)
            return
        const item = comic.comics[index]
        page.pendingDeleteIndex = index
        page.pendingDeleteTitle = item ? item.title : ""
        deleteDialog.open()
    }

    // 导出（解密导出）直接落到私有根目录下的固定 导出 目录
    function requestRestoreComic(index) {
        comic.restoreComicToExport(index)
    }

    // 打开内部漫画库导入列表，不再调用系统文件夹选择框
    function openImportDialog() {
        comic.refreshImportCandidates()
        importDialog.open()
    }

    function isPageSelected(rawIndex) { return selectedPages.indexOf(rawIndex) >= 0 }

    function togglePageSelection(rawIndex) {
        var arr = selectedPages.slice()
        var i = arr.indexOf(rawIndex)
        if (i >= 0) arr.splice(i, 1)
        else arr.push(rawIndex)
        selectedPages = arr
    }

    function enterSelectMode(rawIndex) {
        selectMode = true
        if (rawIndex !== undefined && rawIndex >= 0 && !isPageSelected(rawIndex))
            selectedPages = selectedPages.concat([rawIndex])
    }

    function clearSelection() {
        selectedPages = []
        selectMode = false
    }

    function goPrevChapter() { clearSelection(); comic.prevChapter() }
    function goNextChapter() { clearSelection(); comic.nextChapter() }

    // 隐藏/取消隐藏某一页会让 comic.pages 整体重建，ListView 会把滚动位置清零（跳回章节开头）。
    // 这里在改数据前记住“当前停在哪一页、页内偏移多少”，rebuilt 完再按同一页恢复。
    property string readerAnchorPage: ""
    property int readerAnchorIndex: -1
    property real readerAnchorOffset: 0

    function captureReaderAnchor() {
        readerAnchorPage = ""
        readerAnchorIndex = -1
        readerAnchorOffset = 0
        if (mode !== 2 || reader.count <= 0)
            return
        const probeY = Math.min(Math.max(0, reader.contentY) + 4,
                                Math.max(0, reader.contentHeight - 4))
        const index = reader.indexAt(2, probeY)
        if (index < 0 || index >= reader.count)
            return
        const item = reader.itemAtIndex(index)
        const model = comic.pages
        if (!item || index >= model.length)
            return
        readerAnchorPage = model[index].pageName
        readerAnchorIndex = index
        readerAnchorOffset = reader.contentY - item.y
    }

    function restoreReaderAnchor() {
        if (mode !== 2 || readerAnchorPage.length === 0)
            return
        const model = comic.pages
        let target = -1
        for (let i = 0; i < model.length; ++i) {
            if (model[i].pageName === readerAnchorPage) {
                target = i
                break
            }
        }
        // 锚点页自己就是被隐藏的那张：退回到原来的序号位置，不要跳回开头
        if (target < 0)
            target = Math.min(readerAnchorIndex, model.length - 1)
        readerAnchorPage = ""
        readerAnchorIndex = -1
        if (target < 0)
            return
        reader.positionViewAtIndex(target, ListView.Beginning)
        // positionViewAtIndex 是排队执行的，等它落地后再补偿页内偏移
        const offset = readerAnchorOffset
        readerAnchorOffset = 0
        Qt.callLater(function() {
            reader.contentY = Math.max(0, reader.contentY + offset)
        })
    }

    Connections {
        target: comic
        function onPagesChanged() { Qt.callLater(page.restoreReaderAnchor) }
    }

    // 隐藏/取消隐藏时统一走这两个入口，保证滚动位置不丢
    function hidePageKeepingAnchor(rawIndex, hidden) {
        captureReaderAnchor()
        comic.hidePage(rawIndex, hidden)
    }

    function hidePagesKeepingAnchor(indexes, hidden) {
        captureReaderAnchor()
        comic.hidePages(indexes, hidden)
    }

    onModeChanged: {
        if (mode !== 2) clearSelection()
        if (mode !== 1) clearChapterSelection()
        if (mode !== 0) clearComicSelection()
    }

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

    Rectangle {
        anchors.fill: parent
        color: Style.bg
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Style.pagePadding
        spacing: 10

        // ------------------------------------------------------------ 顶部操作

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            PillButton {
                visible: page.mode > 0
                label: "← 返回"
                onClicked: page.mode = page.mode === 2 ? 1 : 0
            }

            Label {
                text: page.mode === 0 ? "漫画"
                      : page.mode === 1 ? comic.currentComicTitle
                      : comic.currentChapterTitle
                color: Style.text
                font.pixelSize: 20
                font.bold: true
                elide: Text.ElideRight
                Layout.maximumWidth: 520
            }

            Label {
                visible: page.mode === 1 && comic.currentComicSubtitle.length > 0
                text: comic.currentComicSubtitle
                color: Style.textFaint
                font.pixelSize: 12
                elide: Text.ElideRight
                Layout.maximumWidth: 220
            }

            PillButton {
                visible: page.mode === 2
                label: page.selectMode ? "退出多选" : "多选隐藏"
                primary: page.selectMode
                onClicked: {
                    if (page.selectMode) page.clearSelection()
                    else page.enterSelectMode(-1)
                }
            }

            PillButton {
                visible: page.mode === 1
                label: page.chapterSelectMode ? "退出选择" : "选择章节"
                primary: page.chapterSelectMode
                onClicked: {
                    if (page.chapterSelectMode) page.clearChapterSelection()
                    else page.chapterSelectMode = true
                }
            }

            Item { Layout.fillWidth: true }

            PillButton {
                visible: page.mode === 0
                label: comic.importing ? "导入中…" : "导入漫画"
                usable: !comic.importing
                onClicked: page.openImportDialog()
            }
            PillButton {
                visible: comic.currentComic >= 0
                label: comic.restoring ? "导出中…" : "导出"
                usable: !comic.restoring && !comic.importing
                onClicked: comic.restoreComicToExport(-1)
            }
            PillButton {
                label: "刷新"
                onClicked: comic.refresh()
            }
            PillButton {
                visible: page.mode >= 1
                label: comic.syncing ? "同步中…" : "同步本作"
                primary: true
                usable: !comic.syncing && deviceSync.peerConnected && comic.currentComic >= 0
                onClicked: comic.syncComic(-1)
            }
            PillButton {
                visible: page.mode === 0
                label: page.comicSelectMode ? "退出批量" : "批量发送"
                primary: page.comicSelectMode
                onClicked: {
                    if (page.comicSelectMode) page.clearComicSelection()
                    else page.enterComicSelectMode(-1)
                }
            }
            PillButton {
                visible: page.mode === 0 && !page.comicSelectMode
                label: comic.syncing ? "同步中…" : "整库同步"
                usable: !comic.syncing && deviceSync.peerConnected
                onClicked: comic.syncToAndroid()
            }
        }

        // 根目录 / 同步状态
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: comic.rootPath.length > 0 ? comic.rootPath : "未配置私有根目录"
                color: Style.textFaint
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }

            Label {
                visible: comic.importStatus.length > 0
                text: comic.importStatus
                color: comic.importStatus.indexOf("失败") >= 0 ? Style.danger : Style.warning
                font.pixelSize: 11
            }

            Label {
                visible: comic.syncStatus.length > 0
                text: comic.syncStatus
                color: comic.syncStatus.indexOf("失败") >= 0 ? Style.danger : Style.warning
                font.pixelSize: 11
            }

            Label {
                visible: comic.restoreStatus.length > 0
                text: comic.restoreStatus
                color: comic.restoreStatus.indexOf("失败") >= 0 ? Style.danger : Style.warning
                font.pixelSize: 11
            }
        }

        // 打包进度：打包大漫画可能要几十秒到几分钟
        ProgressBar {
            Layout.fillWidth: true
            visible: comic.packaging
            from: 0
            to: 100
            value: comic.packageProgress
        }

        // 后台打包下一部时，同时显示当前一部的传输进度
        Label {
            Layout.fillWidth: true
            visible: typeof deviceSync !== "undefined" && deviceSync.sendActive && comic.syncing
            text: typeof deviceSync === "undefined" ? "" : deviceSync.sendStatus
            color: Style.textSecondary
            font.pixelSize: Style.fontSizeSmall
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Style.border
        }

        // ------------------------------------------------------------ 内容区

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 4

            // 漫画网格
            GridView {
                id: comicGrid
                anchors.fill: parent
                visible: page.mode === 0
                clip: true
                cellWidth: 190
                cellHeight: 292
                anchors.bottomMargin: page.comicSelectMode ? 58 : 0
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: comic.comics

                delegate: Rectangle {
                    id: comicTile
                    required property var modelData

                    width: 178
                    height: 280
                    x: 6
                    y: 6
                    radius: Style.radius
                    color: comicHover.hovered ? Style.surfaceAlt : Style.surface
                    border.width: page.isComicSelected(comicTile.modelData.index) ? 2
                                 : (page.dragTarget === comicTile.modelData.index && page.dragFrom >= 0) ? 2 : 1
                    border.color: page.isComicSelected(comicTile.modelData.index) ? Style.accent
                                  : page.dragTarget === comicTile.modelData.index && page.dragFrom >= 0
                                  ? Style.warning : Style.border
                    opacity: comicTile.modelData.hidden ? 0.62 : 1

                    HoverHandler { id: comicHover }

                    Rectangle {
                        id: comicCover
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 6
                        height: 218
                        radius: Style.radiusSmall
                        color: Style.surfaceAlt
                        clip: true

                        Image {
                            anchors.fill: parent
                            source: comicTile.modelData.coverUrl
                            visible: comicTile.modelData.coverUrl !== ""
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            cache: true
                            sourceSize.width: 360
                            sourceSize.height: 480
                        }

                        Text {
                            anchors.centerIn: parent
                            visible: comicTile.modelData.coverUrl === ""
                            text: "▣"
                            color: Style.accent
                            font.pixelSize: 44
                            opacity: 0.7
                        }

                        // 整部漫画已隐藏的小角标
                        Rectangle {
                            id: comicHiddenBadge
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.margins: 4
                            visible: comicTile.modelData.hidden
                            radius: 3
                            color: "#FFF3E0"
                            width: comicHiddenText.implicitWidth + 10
                            height: comicHiddenText.implicitHeight + 4

                            Label {
                                id: comicHiddenText
                                anchors.centerIn: parent
                                text: "已隐藏"
                                color: "#E65100"
                                font.pixelSize: 10
                            }
                        }

                        // 批量发送多选：选中后封面压暗并显示勾
                        Rectangle {
                            anchors.fill: parent
                            visible: page.comicSelectMode
                                     && page.isComicSelected(comicTile.modelData.index)
                            color: "#22000000"
                        }

                        Rectangle {
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.topMargin: 6
                            anchors.rightMargin: 34
                            visible: page.comicSelectMode
                            width: 24
                            height: 24
                            radius: 12
                            color: page.isComicSelected(comicTile.modelData.index)
                                   ? Style.accent : "#cc111820"
                            border.width: 1
                            border.color: page.isComicSelected(comicTile.modelData.index)
                                          ? Style.accent : "#99ffffff"

                            Text {
                                anchors.centerIn: parent
                                visible: page.isComicSelected(comicTile.modelData.index)
                                text: "✓"
                                color: "#ffffff"
                                font.pixelSize: 14
                            }
                        }
                    }

                    Label {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.bottomMargin: 10
                        text: comicTile.modelData.title
                        color: Style.text
                        font.pixelSize: 13
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Label {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        anchors.bottomMargin: 26
                        visible: comicTile.modelData.subtitle.length > 0
                        text: comicTile.modelData.subtitle
                        color: Style.textFaint
                        font.pixelSize: 10
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onPressAndHold: {
                            comicMenu.comicIndex = comicTile.modelData.index
                            comicMenu.comicTitle = comicTile.modelData.title
                            comicMenu.comicHidden = comicTile.modelData.hidden
                            comicMenu.popup()
                        }
                        onClicked: {
                            if (page.comicSelectMode) {
                                page.toggleComicSelection(comicTile.modelData.index)
                                return
                            }
                            comic.openComic(comicTile.modelData.index)
                            page.mode = 1
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.RightButton
                        onClicked: {
                            comicMenu.comicIndex = comicTile.modelData.index
                            comicMenu.comicTitle = comicTile.modelData.title
                            comicMenu.comicHidden = comicTile.modelData.hidden
                            comicMenu.popup()
                        }
                    }

                    // 拖拽手柄：按住拖到别的格子上松手，漫画顺序就换过来
                    Rectangle {
                        width: 26
                        height: 22
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 4
                        visible: !page.comicSelectMode
                        radius: 5
                        color: comicDragArea.pressed ? Style.accent : "#bb111820"
                        opacity: comicDragArea.pressed || comicHover.hovered ? 1 : 0.55
                        z: 3

                        Text {
                            anchors.centerIn: parent
                            text: "≡"
                            color: "#ffffff"
                            font.pixelSize: 13
                        }

                        MouseArea {
                            id: comicDragArea
                            anchors.fill: parent
                            cursorShape: Qt.OpenHandCursor
                            preventStealing: true
                            onPressed: {
                                const p = mapToItem(page, mouseX, mouseY)
                                page.startComicDrag(comicTile.modelData.index,
                                                    comicTile.modelData.title, p.x, p.y)
                            }
                            onPositionChanged: {
                                if (page.dragFrom < 0)
                                    return
                                const row = page.gridRowAt(comicGrid, comicDragArea, mouseX, mouseY,
                                                           comicGrid.cellWidth, comicGrid.cellHeight)
                                const target = (row >= 0 && row < comic.comics.length)
                                        ? comic.comics[row].index : -1
                                const p = mapToItem(page, mouseX, mouseY)
                                page.updateComicDrag(target, p.x, p.y)
                            }
                            onReleased: page.finishComicDrag()
                            onCanceled: page.clearComicDrag()
                        }
                    }
                }
            }

            // 漫画批量发送：底部操作条
            Rectangle {
                visible: page.mode === 0 && page.comicSelectMode
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 52
                radius: Style.radiusSmall
                color: Style.surface
                border.width: 1
                border.color: Style.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 8

                    Label {
                        text: "已选 " + page.selectedComics.length + " / " + comic.comics.length + " 部"
                        color: Style.text
                        font.pixelSize: 13
                    }

                    Item { Layout.fillWidth: true }

                    PillButton {
                        label: "全选"
                        onClicked: page.selectAllComics()
                    }
                    PillButton {
                        label: "清空"
                        usable: page.selectedComics.length > 0
                        onClicked: page.selectedComics = []
                    }
                    PillButton {
                        label: comic.syncing ? "同步中…" : "发送选中"
                        primary: true
                        usable: !comic.syncing && page.selectedComics.length > 0
                                && deviceSync.peerConnected
                        onClicked: page.sendSelectedComics()
                    }
                }
            }

            // 章节列表
            ListView {
                id: chapterList
                anchors.fill: parent
                // 多选时有底部操作条，给列表留出空间
                anchors.bottomMargin: page.chapterSelectMode ? 58 : 0
                visible: page.mode === 1
                clip: true
                spacing: 6
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: comic.chapters

                delegate: Rectangle {
                    id: chapterRow
                    required property var modelData

                    width: chapterList.width
                    height: 62
                    radius: Style.radiusSmall
                    color: chapterHover.hovered ? Style.surfaceAlt : Style.surface
                    border.width: 1
                    border.color: Style.border
                    opacity: modelData.hidden ? 0.62 : 1

                    HoverHandler { id: chapterHover }

                    // 章节多选时的勾选框
                    Rectangle {
                        id: chapterCheck
                        visible: page.chapterSelectMode
                        width: 20
                        height: 20
                        radius: 5
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        color: page.isChapterSelected(chapterRow.modelData.rawIndex)
                               ? Style.accent : "transparent"
                        border.width: 1
                        border.color: page.isChapterSelected(chapterRow.modelData.rawIndex)
                                      ? Style.accent : Style.border

                        Text {
                            anchors.centerIn: parent
                            visible: page.isChapterSelected(chapterRow.modelData.rawIndex)
                            text: "✓"
                            color: "#ffffff"
                            font.pixelSize: 12
                        }
                    }

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: page.chapterSelectMode ? 40 : 14
                        anchors.right: hideButton.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 4

                        Row {
                            spacing: 8
                            Text {
                                text: chapterRow.modelData.label
                                color: Style.text
                                font.pixelSize: 14
                                font.bold: true
                            }
                            Rectangle {
                                visible: chapterRow.modelData.hidden
                                width: hiddenLabel.implicitWidth + 12
                                height: 18
                                radius: 5
                                color: "#403a2a"
                                Text {
                                    id: hiddenLabel
                                    anchors.centerIn: parent
                                    text: "已隐藏"
                                    color: Style.warning
                                    font.pixelSize: 10
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            text: chapterRow.modelData.name
                            color: Style.textDim
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }

                    Text {
                        anchors.right: hideButton.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        text: chapterRow.modelData.pageCount + " 页"
                        color: Style.textFaint
                        font.pixelSize: 11
                    }

                    PillButton {
                        id: hideButton
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        label: chapterRow.modelData.hidden ? "取消隐藏" : "隐藏"
                        onClicked: comic.hideChapter(chapterRow.modelData.rawIndex,
                                                     !chapterRow.modelData.hidden)
                    }

                    MouseArea {
                        anchors.fill: parent
                        anchors.rightMargin: hideButton.width + 20
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (page.chapterSelectMode) {
                                page.toggleChapterSelection(chapterRow.modelData.rawIndex)
                                return
                            }
                            comic.openChapter(chapterRow.modelData.rawIndex)
                            page.mode = 2
                        }
                    }
                }
            }

            // 章节多选：底部操作条
            Rectangle {
                visible: page.mode === 1 && page.chapterSelectMode
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 52
                radius: Style.radiusSmall
                color: Style.surface
                border.width: 1
                border.color: Style.border

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 8

                    Label {
                        text: "已选 " + page.selectedChapters.length + " / " + comic.chapters.length + " 章"
                        color: Style.text
                        font.pixelSize: 13
                    }

                    Item { Layout.fillWidth: true }

                    PillButton {
                        label: "全选"
                        onClicked: page.selectAllChapters()
                    }
                    PillButton {
                        label: "清空"
                        usable: page.selectedChapters.length > 0
                        onClicked: page.selectedChapters = []
                    }
                    PillButton {
                        label: comic.syncing ? "同步中…" : "发送到手机"
                        primary: true
                        usable: !comic.syncing && page.selectedChapters.length > 0
                                && deviceSync.peerConnected
                        onClicked: {
                            comic.syncChapters(page.selectedChapters)
                            page.clearChapterSelection()
                        }
                    }
                }
            }

            // 阅读器
            ListView {
                id: reader
                anchors.fill: parent
                visible: page.mode === 2
                clip: true
                // 页与页之间不留空隙：页面自带上下留白，再隔 2px 就会显出一条深色细线
                spacing: 0
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: comic.pages
                focus: page.mode === 2

                Keys.onLeftPressed: page.goPrevChapter()
                Keys.onRightPressed: page.goNextChapter()
                Keys.onEscapePressed: {
                    if (page.selectMode) page.clearSelection()
                    else page.mode = 1
                }

                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.Trackpad
                    onWheel: function (event) {
                        // 横向滚动切章；纵向滚轮手动滚动，避免被 Handler 吞掉后无法翻页
                        if (!page.selectMode
                            && Math.abs(event.angleDelta.x) > Math.abs(event.angleDelta.y)) {
                            if (event.angleDelta.x < 0)
                                page.goNextChapter()
                            else
                                page.goPrevChapter()
                        } else {
                            const pixelY = event.pixelDelta.y
                            const step = pixelY !== 0 ? pixelY : event.angleDelta.y * 1.5
                            const maxY = Math.max(0, reader.contentHeight - reader.height)
                            reader.contentY = Math.max(0, Math.min(maxY, reader.contentY - step))
                        }
                        event.accepted = true
                    }
                }

                delegate: Item {
                    id: pageItem
                    required property var modelData

                    width: reader.width
                    height: pageImage.height

                    Image {
                        id: pageImage
                        // 按原始尺寸显示并居中；只有超过窗口宽度时才等比缩小，不拉伸
                        readonly property real naturalWidth: implicitWidth > 0 ? implicitWidth : 720
                        readonly property real naturalHeight: implicitHeight > 0 ? implicitHeight : 1000
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(naturalWidth, reader.width)
                        height: width * naturalHeight / naturalWidth
                        source: pageItem.modelData.url
                        asynchronous: true
                        cache: false
                        fillMode: Image.PreserveAspectFit
                        opacity: pageItem.modelData.hidden ? 0.55 : 1
                    }

                    // 隐藏态边框：选中时由选中态边框覆盖
                    Rectangle {
                        anchors.fill: pageImage
                        visible: pageItem.modelData.hidden
                                 && !page.isPageSelected(pageItem.modelData.rawIndex)
                        color: "transparent"
                        border.width: 2
                        border.color: Style.warning
                    }

                    // 选中态边框 + 勾选
                    Rectangle {
                        anchors.fill: pageImage
                        visible: page.selectMode
                                 && page.isPageSelected(pageItem.modelData.rawIndex)
                        color: "transparent"
                        border.width: 3
                        border.color: Style.accent

                        Rectangle {
                            width: 26
                            height: 26
                            radius: 13
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.margins: 8
                            color: Style.accent
                            Text {
                                anchors.centerIn: parent
                                text: "✓"
                                color: "#ffffff"
                                font.pixelSize: 15
                            }
                        }
                    }

                    // 多选模式下点选切换（TapHandler 不影响列表纵向滚动）
                    TapHandler {
                        onTapped: if (page.selectMode)
                            page.togglePageSelection(pageItem.modelData.rawIndex)
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 12
                        visible: pageItem.modelData.hidden && !page.selectMode
                        width: hiddenPageText.implicitWidth + 16
                        height: 24
                        radius: 6
                        color: "#cc1b1f27"
                        border.width: 1
                        border.color: Style.warning
                        Text {
                            id: hiddenPageText
                            anchors.centerIn: parent
                            text: "已隐藏"
                            color: Style.warning
                            font.pixelSize: 11
                        }
                    }

                    PillButton {
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 12
                        visible: pageHover.hovered && !pageItem.modelData.hidden
                                 && !page.selectMode
                        label: "隐藏"
                        onClicked: page.hidePageKeepingAnchor(pageItem.modelData.rawIndex, true)
                    }

                    PillButton {
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 12
                        visible: pageItem.modelData.hidden && !page.selectMode
                        label: "取消隐藏"
                        onClicked: page.hidePageKeepingAnchor(pageItem.modelData.rawIndex, false)
                    }

                    HoverHandler { id: pageHover }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.RightButton
                        onClicked: {
                            pageMenu.rawIndex = pageItem.modelData.rawIndex
                            pageMenu.hidden = pageItem.modelData.hidden
                            pageMenu.popup()
                        }
                    }
                }
            }

            // 多选模式底部操作栏
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                visible: page.mode === 2 && page.selectMode
                height: 52
                color: "#1a1f27"
                border.width: 1
                border.color: Style.border
                z: 10

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 8

                    PillButton {
                        label: "取消"
                        onClicked: page.clearSelection()
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: "已选 " + page.selectedPages.length + " 张"
                        color: Style.text
                        font.pixelSize: 13
                    }
                    PillButton {
                        label: "隐藏"
                        primary: true
                        usable: page.selectedPages.length > 0
                        onClicked: {
                            page.hidePagesKeepingAnchor(page.selectedPages, true)
                            page.clearSelection()
                        }
                    }
                    PillButton {
                        label: "取消隐藏"
                        usable: page.selectedPages.length > 0
                        onClicked: {
                            page.hidePagesKeepingAnchor(page.selectedPages, false)
                            page.clearSelection()
                        }
                    }
                }
            }

            // 空态
            Column {
                anchors.centerIn: parent
                spacing: 8
                visible: page.mode === 0 && comic.comics.length === 0

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: comic.rootPath.length === 0 ? "请先配置私有根目录" : "没有找到漫画"
                    color: Style.textDim
                    font.pixelSize: 15
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: comic.rootPath.length === 0
                          ? "在设置里选择私有根目录后，漫画会保存到其“漫画”子目录"
                          : "点击“导入漫画”从 comic-library 列表选择"
                    color: Style.textFaint
                    font.pixelSize: 12
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: comic.rootPath.length > 0
                    text: "漫画可能已隐藏，可在设置里打开“显示隐藏漫画”"
                    color: Style.textFaint
                    font.pixelSize: 12
                }
                PillButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    label: comic.importing ? "导入中…" : "导入漫画"
                    primary: true
                    usable: comic.rootPath.length > 0 && !comic.importing
                    onClicked: page.openImportDialog()
                }
            }

            Column {
                anchors.centerIn: parent
                spacing: 8
                visible: page.mode === 1 && comic.chapters.length === 0

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "没有可显示的章节"
                    color: Style.textDim
                    font.pixelSize: 15
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "部分章节可能已隐藏，可在设置里打开“显示隐藏章节”"
                    color: Style.textFaint
                    font.pixelSize: 12
                }
            }

            Column {
                anchors.centerIn: parent
                spacing: 8
                visible: page.mode === 2 && comic.pages.length === 0

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "本章没有可显示的图片"
                    color: Style.textDim
                    font.pixelSize: 15
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "图片可能已隐藏，可在设置里打开“显示隐藏图片”"
                    color: Style.textFaint
                    font.pixelSize: 12
                }
            }
        }

        // 阅读器章节切换
        RowLayout {
            Layout.fillWidth: true
            visible: page.mode === 2
            spacing: 8

            PillButton {
                label: "上一章"
                onClicked: comic.prevChapter()
            }
            Label {
                Layout.fillWidth: true
                text: comic.currentChapterTitle
                color: Style.textDim
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
            }
            PillButton {
                label: "下一章"
                onClicked: comic.nextChapter()
            }
        }
    }

    // 右键菜单：隐藏/取消隐藏当前图片
    Menu {
        id: pageMenu
        property int rawIndex: -1
        property bool hidden: false

        MenuItem {
            text: pageMenu.hidden ? "取消隐藏此图片" : "隐藏此图片"
            onTriggered: page.hidePageKeepingAnchor(pageMenu.rawIndex, !pageMenu.hidden)
        }
        MenuSeparator {}
        MenuItem {
            text: "批量选择（多选）"
            onTriggered: page.enterSelectMode(pageMenu.rawIndex)
        }
    }

    // 右键/长按菜单：隐藏、取消隐藏或删除整部漫画
    Menu {
        id: comicMenu
        property int comicIndex: -1
        property string comicTitle: ""
        property bool comicHidden: false

        MenuItem {
            text: "移到最前"
            enabled: comicMenu.comicIndex >= 0
            onTriggered: comic.moveComicToFront(comicMenu.comicIndex)
        }
        MenuItem {
            text: comicMenu.comicHidden ? "取消隐藏此漫画" : "隐藏此漫画"
            onTriggered: comic.hideComic(comicMenu.comicIndex, !comicMenu.comicHidden)
        }
        MenuItem {
            text: "勾选这部批量发送"
            enabled: comicMenu.comicIndex >= 0
            onTriggered: page.enterComicSelectMode(comicMenu.comicIndex)
        }
        MenuItem {
            text: "同步此漫画到手机"
            enabled: comic.currentComic >= 0 || comicMenu.comicIndex >= 0
            onTriggered: comic.syncComic(comicMenu.comicIndex)
        }
        MenuItem {
            text: "导出（解密图片到 导出 目录）"
            onTriggered: page.requestRestoreComic(comicMenu.comicIndex)
        }
        MenuSeparator {}
        MenuItem {
            text: comicMenu.comicTitle.length > 0
                  ? "删除《" + comicMenu.comicTitle + "》"
                  : "删除此漫画"
            onTriggered: page.requestDeleteComic(comicMenu.comicIndex)
        }
    }

    MessageDialog {
        id: deleteDialog
        title: "删除漫画"
        text: "确定删除《" + page.pendingDeleteTitle + "》？"
        informativeText: "此操作不可恢复，将删除整部漫画（含所有章节与图片）。"
        buttons: MessageDialog.Yes | MessageDialog.No
        onAccepted: comic.deleteComic(page.pendingDeleteIndex)
    }

    Dialog {
        id: deleteProgressDialog
        title: "删除漫画"
        modal: true
        closePolicy: Popup.NoAutoClose
        standardButtons: Dialog.NoButton
        width: Math.min(460, page.width - 40)
        visible: comic.deleting
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                Layout.fillWidth: true
                text: comic.deleteStatus
                wrapMode: Text.Wrap
            }
            ProgressBar {
                Layout.fillWidth: true
                from: 0
                to: 100
                value: Math.max(0, comic.deleteProgress)
                indeterminate: comic.deleteProgress < 0
            }
        }
    }

    Dialog {
        id: importDialog
        title: "从漫画库导入"
        modal: true
        closePolicy: Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.NoButton
        width: Math.min(760, page.width - 40)
        height: Math.min(620, page.height - 40)
        padding: 16

        contentItem: ColumnLayout {
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: "来源：" + (comic.importSourcePath.length > 0
                                  ? comic.importSourcePath
                                  : "未找到 comic-library/comic")
                color: Style.textFaint
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: comic.importSummary
                    color: Style.textDim
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }

                Label {
                    visible: comic.importing
                    text: comic.importStatus
                    color: Style.warning
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }

                PillButton {
                    label: "下载漫画"
                    primary: true
                    onClicked: comic.startComicDownloadService()
                }

                PillButton {
                    label: "刷新"
                    usable: !comic.importing
                    onClicked: comic.refreshImportCandidates()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Style.radiusSmall
                color: Style.surface
                border.width: 1
                border.color: Style.border

                ListView {
                    id: importList
                    anchors.fill: parent
                    anchors.margins: 8
                    clip: true
                    spacing: 8
                    model: comic.importCandidates
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        required property var modelData
                        width: importList.width
                        height: 66
                        radius: Style.radiusSmall
                        color: Style.surfaceAlt
                        border.width: 1
                        border.color: modelData.needsUpdate ? "#6b5122" : Style.border

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 10

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    color: Style.text
                                    font.pixelSize: 14
                                    elide: Text.ElideRight
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.subtitle.length > 0
                                          ? modelData.detail + " · " + modelData.subtitle
                                          : modelData.detail
                                    color: Style.textFaint
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }
                            }

                            Rectangle {
                                Layout.preferredWidth: importStatusLabel.implicitWidth + 16
                                Layout.preferredHeight: 24
                                Layout.alignment: Qt.AlignVCenter
                                radius: 12
                                color: modelData.needsUpdate ? "#3a3020"
                                       : modelData.imported ? "#1f2f27"
                                       : "#2b303c"
                                border.width: 1
                                border.color: modelData.needsUpdate ? "#7a5d25"
                                              : modelData.imported ? "#2e5a43"
                                              : Style.border

                                Label {
                                    id: importStatusLabel
                                    anchors.centerIn: parent
                                    text: modelData.statusText
                                    color: modelData.needsUpdate ? Style.warning
                                           : modelData.imported ? Style.success
                                           : Style.textDim
                                    font.pixelSize: 11
                                }
                            }

                            PillButton {
                                visible: modelData.actionKind !== "none"
                                label: modelData.actionText
                                primary: modelData.actionKind === "update"
                                usable: !comic.importing
                                onClicked: comic.importLibraryComic(modelData.index)
                            }
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: importList.count === 0
                    width: parent.width - 40
                    text: comic.importSummary.length > 0 ? comic.importSummary
                                                          : "没有找到可导入的漫画"
                    color: Style.textFaint
                    font.pixelSize: 13
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Label {
                    Layout.fillWidth: true
                    text: comic.comicWebStatus.length > 0
                          ? comic.comicWebStatus
                          : "已导入的漫画不会重复添加；更新会用新版替换旧漫画。"
                    color: comic.comicWebStatus.length > 0 ? Style.warning : Style.textFaint
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }

                PillButton {
                    label: "关闭"
                    onClicked: importDialog.close()
                }
            }
        }
    }

    // 漫画模块自己的提示条
    Rectangle {
        id: comicToast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 18
        width: comicToastText.implicitWidth + 32
        height: 40
        radius: 10
        color: "#f2232833"
        border.width: 1
        border.color: Style.border
        opacity: 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 160 } }

        Text {
            id: comicToastText
            anchors.centerIn: parent
            color: Style.text
            font.pixelSize: 13
        }

        Timer {
            id: comicToastTimer
            interval: 3200
            onTriggered: {
                comicToast.opacity = 0
                comic.clearNotice()
            }
        }
    }

    Connections {
        target: comic
        function onNoticeChanged() {
            if (comic.notice.length === 0)
                return
            comicToastText.text = comic.notice
            comicToast.opacity = 1
            comicToastTimer.restart()
        }
    }

    // 切换章节时回到顶部
    Connections {
        target: comic
        function onPagesChanged() {
            if (page.mode === 2)
                reader.positionViewAtBeginning()
        }
    }

    // 拖动漫画时跟随鼠标的小标签
    Rectangle {
        id: comicDragGhost
        visible: page.dragFrom >= 0
        x: Math.min(page.dragX + 14, page.width - width - 4)
        y: Math.min(page.dragY + 14, page.height - height - 4)
        width: comicGhostLabel.implicitWidth + 18
        height: 26
        radius: 8
        color: "#ee1f2733"
        border.width: 1
        border.color: Style.accent
        z: 1000

        Text {
            id: comicGhostLabel
            anchors.centerIn: parent
            text: page.dragName
            color: "#ffffff"
            font.pixelSize: 12
            elide: Text.ElideRight
            width: Math.min(implicitWidth, 220)
        }
    }
}
