import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "js/style.js" as Style

ApplicationWindow {
    id: appWindow

    width: 1180
    height: 780
    minimumWidth: 940
    minimumHeight: 620
    visible: true
    color: Style.bg
    title: "私密相册"

    property int viewerRecordId: -1
    property string viewerKind: ""

    function openViewer(id, type) {
        viewerRecordId = id
        if (type === vault.TypeVideo)
            viewerKind = "video"
        else if (type === vault.TypeDoc)
            viewerKind = "doc"
        else
            viewerKind = "image"
    }

    function closeViewer() {
        viewerKind = ""
        viewerRecordId = -1
    }

    UnlockPage {
        anchors.fill: parent
        visible: !vault.unlocked
    }

    LibraryPage {
        anchors.fill: parent
        visible: vault.unlocked
        onOpenViewer: function (id, type) {
            appWindow.openViewer(id, type)
        }
    }

    Loader {
        id: viewerLoader
        anchors.fill: parent
        active: appWindow.viewerKind !== ""
        // 注意：viewerKind 为空时必须返回 null。否则三元表达式会落到最后的 else 分支，
        // active 先翻 true 的瞬间 Loader 会拿 docComp 去实例化，于是点视频会误开 DocViewer。
        sourceComponent: appWindow.viewerKind === "" ? null
                         : appWindow.viewerKind === "image" ? imageComp
                         : appWindow.viewerKind === "video" ? videoComp : docComp

        onLoaded: {
            item.recordId = appWindow.viewerRecordId
            item.forceActiveFocus()
        }
    }

    Component {
        id: imageComp
        ImageViewer {
            onClosed: appWindow.closeViewer()
        }
    }

    Component {
        id: videoComp
        VideoPlayer {
            onClosed: appWindow.closeViewer()
        }
    }

    Component {
        id: docComp
        DocViewer {
            onClosed: appWindow.closeViewer()
        }
    }
}
