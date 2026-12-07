import QtQuick 2.12
import Eos.Window 0.1

WebOSWindow {
    width: 1920; height: 1080
    appId: "com.example.w26probe"
    windowType: "_WEBOS_WINDOW_TYPE_SCREENSAVER"
    visible: true
    color: "black"
Rectangle {
    anchors.fill: parent
    id: scene

    gradient: Gradient {
        GradientStop { position: 0.0; color: "#0b3d91" }
        GradientStop { position: 1.0; color: "#00a86b" }
    }

    Column {
        anchors.centerIn: parent
        spacing: 30
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "webOS 26 userland on LG C1"
            color: "white"; font.pixelSize: 96; font.bold: true
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "Qt " + Qt.application.version + "  •  kernel 4.4  •  Mali-G51  •  " + Qt.platform.os
            color: "#e0ffe0"; font.pixelSize: 40
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "frame " + scene.frames
            color: "yellow"; font.pixelSize: 40
        }
    }

    property int frames: 0
    Rectangle {
        id: spinner
        width: 160; height: 160; radius: 24
        color: "#ff5a36"
        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 80
        RotationAnimation on rotation { from: 0; to: 360; duration: 2000; loops: Animation.Infinite }
    }
    Timer { interval: 100; running: true; repeat: true; onTriggered: scene.frames++ }
}
}
