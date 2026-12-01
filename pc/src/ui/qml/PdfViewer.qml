import QtQuick
import QtQuick.Pdf
import "js/style.js" as Style

// PDF 预览：Qt PDF 的 PdfMultiPageView 自带翻页、缩放、页码工具栏。
// 注意 PdfDocument 的 source 必须是"原名可访问"的文件：这里传的就是 .private 物理路径，
// Qt PDF 只按内容解析，不关心扩展名。
Item {
    id: root

    property int recordId: -1
    property url source: ""

    Rectangle { anchors.fill: parent; color: Style.bg }

    PdfDocument {
        id: doc
        source: root.source
    }

    PdfMultiPageView {
        anchors.fill: parent
        document: doc
        visible: doc.status !== PdfDocument.Error
    }

    Column {
        anchors.centerIn: parent
        spacing: 10
        visible: doc.status === PdfDocument.Error

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "PDF 打不开"
            color: Style.danger
            font.pixelSize: 16
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "文件可能已损坏或加了密，可以试试点右上角“用系统程序打开”。"
            color: Style.textDim
            font.pixelSize: 13
        }
    }
}
