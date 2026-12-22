import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: consent
    objectName: "storeConsent"
    title: reading ? "Privacy policy" : "iSpentIt"
    required property string privacyPolicy
    property bool agreed: false
    property bool reading: false
    width: 660
    height: 620
    minimumWidth: Math.max(420, quitButton.implicitWidth + agreeButton.implicitWidth + 64)
    minimumHeight: 360
    Theme { id: theme }
    color: theme.window
    palette.window: theme.window
    palette.windowText: theme.text
    palette.base: theme.surface
    palette.text: theme.text
    palette.button: theme.button
    palette.buttonText: theme.text
    palette.highlight: theme.highlight
    palette.highlightedText: theme.highlightedText
    palette.mid: theme.border

    function back() {
        reading = false
        readButton.forceActiveFocus()
    }
    Shortcut {
        sequence: "Escape"
        onActivated: { if (consent.reading) consent.back(); else consent.close() }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 28
        spacing: 20
        ScrollView {
            id: intro
            visible: !consent.reading
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: intro.availableWidth
                spacing: 14
                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 80
                    Layout.preferredHeight: 80
                    source: "qrc:/ispentit/images/iSpentIt_" + (theme.dark ? "dark" : "light") + "_256.png"
                    Accessible.ignored: true
                }
                Label { text: "iSpentIt"; font.pixelSize: 28; font.bold: true; Layout.alignment: Qt.AlignHCenter }
                Label { text: "Where did my money go?"; Layout.alignment: Qt.AlignHCenter }
                Label {
                    text: "Your data, your choice."
                    font.pixelSize: 22; font.bold: true
                    Layout.topMargin: 12
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "iSpentIt needs your permission to store and process your financial information on your computer."
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "Your transactions, account details and imported statements are stored in the file you choose."
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "iSpentIt does not connect to your bank or send your financial information to anyone."
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "You can protect your file with a password."
                }
            }
        }
        ScrollView {
            id: policyView
            visible: consent.reading
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            TextArea {
                id: policyText
                objectName: "consentPolicyText"
                Accessible.name: "Privacy policy"
                textFormat: TextEdit.MarkdownText
                text: consent.privacyPolicy
                wrapMode: TextEdit.Wrap
                readOnly: true
                selectByMouse: true
                activeFocusOnTab: true
                Keys.onEscapePressed: consent.back()
            }
        }
        Button {
            id: readButton
            objectName: "readPrivacy"
            visible: !consent.reading
            text: "Read the privacy policy"
            focus: true
            onClicked: {
                consent.reading = true
                policyView.contentItem.contentY = 0
                policyText.forceActiveFocus()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                objectName: "consentBack"
                visible: consent.reading
                text: "Back"
                onClicked: consent.back()
            }
            Item { Layout.fillWidth: true }
            Button { id: quitButton; objectName: "consentQuit"; text: "Quit"; onClicked: consent.close() }
            Button {
                id: agreeButton
                objectName: "consentAgree"
                visible: !consent.reading
                text: "I agree and wish to continue"
                onClicked: { consent.agreed = true; consent.hide() }
            }
        }
    }
}
