import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// New bookmark / edit bookmark. The protocol picker drives which fields are
// shown — the catalogue in protocols.cpp is the single source of truth, so a
// backend gains a field here the moment it gains one there.
Dialog {
    id: dialog

    property var theme: backend.theme
    // Empty for a bookmark that does not exist yet.
    property string bookmarkId: ""
    property var protocolList: backend.protocolList()
    readonly property var protocol: protocolList[protocolBox.currentIndex]

    signal connectRequested(string bookmarkId)

    // The SFTP auth selector's three rows, in order. Kept here rather than
    // inline so edit() and persist() can name them.
    readonly property int authAgent: 0
    readonly property int authKeyFile: 1
    readonly property int authPassword: 2
    // Whether the password row is the one the user is filling in. Backends
    // without a key file (everything but SFTP) only ever have a password.
    readonly property bool passwordChosen:
        !dialog.protocol.hasKeyFile || authBox.currentIndex === dialog.authPassword

    // Bookmark::Auth, which is Default/Agent/KeyFile/Password. A backend with
    // no key file to offer stays on Default: it has no choice to record.
    function authValue() {
        if (!dialog.protocol.hasKeyFile)
            return 0
        return authBox.currentIndex + 1
    }

    // Loads an existing bookmark, or resets to a blank SFTP one.
    function edit(id) {
        bookmarkId = id || ""
        passwordField.text = ""
        savePassword.checked = backend.keychainAvailable

        var b = id ? backend.bookmarks.get(id) : null
        if (b && b.id) {
            protocolBox.currentIndex = indexOfProtocol(b.type)
            nicknameField.text = b.nickname
            hostField.text = b.host
            portField.text = b.port > 0 ? String(b.port) : ""
            userField.text = b.user
            pathField.text = b.path
            regionField.text = b.options["region"] || ""
            endpointField.text = b.options["endpoint"] || ""
            providerField.text = b.options["provider"] || ""
            serviceAccountField.text = b.options["service_account_file"] || ""
            keyFileField.text = b.options["key_file"] || ""
            // Default — a bookmark saved before this selector existed — means
            // the backend's ordinary way in, which for SFTP is a password.
            authBox.currentIndex = b.auth > 0 ? b.auth - 1 : dialog.authPassword
        } else {
            protocolBox.currentIndex = indexOfProtocol("sftp")
            nicknameField.text = ""
            hostField.text = ""
            portField.text = ""
            userField.text = ""
            pathField.text = ""
            regionField.text = ""
            endpointField.text = ""
            providerField.text = ""
            serviceAccountField.text = ""
            keyFileField.text = ""
            // The agent is the right default when there is one to use, and a
            // promise we cannot keep when there is not.
            authBox.currentIndex = backend.sshAgentAvailable ? dialog.authAgent
                                                             : dialog.authKeyFile
        }
        open()
    }

    function indexOfProtocol(type) {
        for (var i = 0; i < protocolList.length; ++i)
            if (protocolList[i].id === type)
                return i
        return 0
    }

    // Writes the bookmark and its password, and hands back the id.
    function persist() {
        var options = {}
        if (protocol.hasRegion && regionField.text !== "")
            options["region"] = regionField.text
        if (protocol.hasEndpoint && endpointField.text !== "")
            options["endpoint"] = endpointField.text
        if (protocol.hasProvider && providerField.text !== "")
            options["provider"] = providerField.text
        if (protocol.hasServiceAccount && serviceAccountField.text !== "")
            options["service_account_file"] = serviceAccountField.text
        if (protocol.hasKeyFile && authBox.currentIndex === dialog.authKeyFile
                && keyFileField.text !== "")
            options["key_file"] = keyFileField.text

        var saved = backend.bookmarks.put({
            "id": bookmarkId,
            "nickname": nicknameField.text,
            "type": protocol.id,
            "host": hostField.text,
            "port": portField.text === "" ? 0 : parseInt(portField.text),
            "user": userField.text,
            "path": pathField.text,
            "auth": dialog.authValue(),
            "options": options
        })
        bookmarkId = saved

        // The password takes a separate road: the keyring, never the file.
        if (protocol.hasPassword && dialog.passwordChosen && savePassword.checked
                && passwordField.text !== "")
            backend.savePassword(saved, backend.bookmarks.get(saved).displayName,
                                 passwordField.text)
        // Choosing the agent or a key file means the password is not how this
        // bookmark connects any more, so it does not stay in the keyring
        // waiting to be someone's surprise.
        if (protocol.hasPassword && !dialog.passwordChosen)
            backend.savePassword(saved, "", "")
        return saved
    }

    title: bookmarkId === "" ? qsTr("New bookmark") : qsTr("Edit bookmark")
    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(520, parent ? parent.width - 48 : 520)
    closePolicy: Popup.CloseOnEscape

    Material.theme: dialog.theme.isDark ? Material.Dark : Material.Light
    Material.accent: dialog.theme.accent
    Material.background: dialog.theme.lighterBackground
    Material.foreground: dialog.theme.foreground

    contentItem: Flickable {
        implicitHeight: Math.min(content.implicitHeight, 460)
        contentHeight: content.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: content
            width: parent.width
            spacing: Math.round(10 * dialog.theme.textScale)

            ComboBox {
                id: protocolBox
                Layout.fillWidth: true
                model: dialog.protocolList
                textRole: "name"
            }

            // OAuth backends are listed but not faked: the note says exactly
            // what to do instead, and Connect stays disabled.
            Label {
                Layout.fillWidth: true
                visible: !dialog.protocol.connectable
                text: dialog.protocol.note
                color: dialog.theme.yellow
                wrapMode: Text.WordWrap
                font.pixelSize: dialog.theme.fontSubtitle
            }

            TextField {
                id: hostField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasHost
                placeholderText: dialog.protocol.hostLabel
            }

            TextField {
                id: portField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasPort
                placeholderText: dialog.protocol.defaultPort > 0
                                 ? qsTr("Port (default %1)").arg(dialog.protocol.defaultPort)
                                 : qsTr("Port")
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 0; top: 65535 }
            }

            TextField {
                id: userField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasUser
                placeholderText: dialog.protocol.userLabel
            }

            // SFTP is the one backend with three ways in. The catalogue says so
            // through hasKeyFile, so nothing here is an sftp special case.
            ComboBox {
                id: authBox
                objectName: "sftpAuthBox"
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasKeyFile
                model: [qsTr("SSH agent"), qsTr("Key file"), qsTr("Password")]
                displayText: qsTr("Authentication: %1").arg(currentText)
            }

            Label {
                Layout.fillWidth: true
                visible: authBox.visible && authBox.currentIndex === dialog.authAgent
                         && !backend.sshAgentAvailable
                text: qsTr("No SSH agent is running, so there is no key to offer. "
                           + "Start one, or choose a key file.")
                color: dialog.theme.yellow
                wrapMode: Text.WordWrap
                font.pixelSize: dialog.theme.fontBody
            }

            TextField {
                id: keyFileField
                objectName: "keyFileField"
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasKeyFile
                         && authBox.currentIndex === dialog.authKeyFile
                placeholderText: qsTr("Private key file, e.g. ~/.ssh/id_ed25519")
            }

            RowLayout {
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasPassword
                         && dialog.passwordChosen
                spacing: Math.round(6 * dialog.theme.textScale)

                TextField {
                    id: passwordField
                    Layout.fillWidth: true
                    placeholderText: dialog.protocol.passLabel
                    echoMode: revealButton.checked ? TextInput.Normal : TextInput.Password
                }

                ToolButton {
                    id: revealButton
                    checkable: true
                    text: checked ? "●" : "○"
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Show the password")
                }
            }

            TextField {
                id: regionField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasRegion
                placeholderText: qsTr("Region (optional)")
            }

            TextField {
                id: endpointField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasEndpoint
                placeholderText: qsTr("Endpoint (optional, for S3-compatible services)")
            }

            TextField {
                id: providerField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasProvider
                placeholderText: qsTr("Provider (optional, e.g. Minio, Wasabi)")
            }

            TextField {
                id: serviceAccountField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasServiceAccount
                placeholderText: qsTr("Service account JSON file")
            }

            TextField {
                id: pathField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasPath
                placeholderText: qsTr("Initial directory (optional)")
            }

            TextField {
                id: nicknameField
                Layout.fillWidth: true
                visible: dialog.protocol.connectable
                placeholderText: qsTr("Nickname (optional)")
            }

            Switch {
                id: savePassword
                visible: dialog.protocol.connectable && dialog.protocol.hasPassword
                         && dialog.passwordChosen
                enabled: backend.keychainAvailable
                text: backend.keychainAvailable
                      ? qsTr("Save the password in the keyring")
                      : qsTr("No keyring is running")
            }

            Label {
                Layout.fillWidth: true
                visible: dialog.protocol.connectable && dialog.protocol.hasPassword
                         && dialog.passwordChosen && !backend.keychainAvailable
                text: qsTr("The password will be remembered until Omaport closes, and "
                           + "never written to disk.")
                color: dialog.theme.darkForeground
                wrapMode: Text.WordWrap
                font.pixelSize: dialog.theme.fontBody
            }
        }
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            flat: true
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            onClicked: dialog.close()
        }

        Button {
            text: qsTr("Save")
            flat: true
            enabled: dialog.protocol.connectable
            DialogButtonBox.buttonRole: DialogButtonBox.ApplyRole
            onClicked: {
                dialog.persist()
                dialog.close()
            }
        }

        AccentButton {
            text: qsTr("Connect")
            enabled: dialog.protocol.connectable && backend.rcloneReady
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: {
                var id = dialog.persist()
                dialog.close()
                dialog.connectRequested(id)
            }
        }
    }
}
