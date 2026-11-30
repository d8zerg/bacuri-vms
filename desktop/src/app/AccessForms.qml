pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property SiteAdministration controller
    required property Workspace workspace
    required property var selection
    required property string section
    readonly property var snapshot: controller.data
    readonly property var users: snapshot.users || []
    readonly property var groups: snapshot["resource-groups"] || []
    readonly property var points: snapshot.points || []
    readonly property var provider: snapshot["identity/provider"] || {}
    readonly property var actions: [
        ["view", qsTr("Live and archive video")], ["audio", qsTr("Listen to audio")],
        ["audio_record", qsTr("Record audio")], ["audio_talk", qsTr("Talk to camera")],
        ["ptz", qsTr("PTZ control")], ["protect", qsTr("Protect an interval")],
        ["export", qsTr("Export original")], ["export_masked", qsTr("Export with masks")],
        ["record", qsTr("Control recording")], ["configure", qsTr("Configure camera")]]
    spacing: Tokens.space2
    function choice(rows, title) { return rows.map(r => ({text:r[title], value:r.id})) }
    function name(rows, id, key) { return rows.find(r => r.id === id)?.[key] || id || "" }
    function grantName(g) {
        const action = actions.find(a => a[0] === g.action)?.[1] || (g.action === "view_ptz" ? qsTr("Video and PTZ") : g.action)
        const target = g.group_id ? name(groups,g.group_id,"name") : name(points,g.point_id,"name")
        const bounds = g.begin_us != null && g.end_us != null
            ? [g.begin_us, g.end_us].map(us => new Date(Number(us) / 1000).toISOString()).join(" / ") : ""
        return name(users,g.user_id,"username") + " · " + target + " · " + action +
               (bounds ? " · " + bounds : "")
    }
    readonly property var auditLabels: ({
        "site_roles.insert": qsTr("Site role assigned"),
        "site_roles.update": qsTr("Site account changed"),
        "site_roles.delete": qsTr("Site role removed"),
        "point_grants.insert": qsTr("Point access granted"),
        "point_grants.update": qsTr("Point access changed"),
        "point_grants.delete": qsTr("Point access revoked"),
        "export_grants.insert": qsTr("Recording export allowed"),
        "export_grants.update": qsTr("Export permission changed"),
        "export_grants.delete": qsTr("Export permission revoked"),
        "scoped_grants.insert": qsTr("Permission granted"),
        "scoped_grants.update": qsTr("Permission changed"),
        "scoped_grants.delete": qsTr("Permission revoked"),
        "resource_groups.insert": qsTr("Group created"),
        "resource_groups.update": qsTr("Group changed"),
        "resource_groups.delete": qsTr("Group deleted"),
        "group_points.insert": qsTr("Point added to a group"),
        "group_points.update": qsTr("Point group binding changed"),
        "group_points.delete": qsTr("Point removed from a group"),
        "privacy_policies.insert": qsTr("Privacy policy added"),
        "privacy_policies.update": qsTr("Privacy policy changed"),
        "privacy_policies.delete": qsTr("Privacy policy removed"),
        "identity_providers.insert": qsTr("Sign-in provider added"),
        "identity_providers.update": qsTr("Sign-in provider changed"),
        "identity_providers.delete": qsTr("Sign-in provider removed"),
        "external_identities.insert": qsTr("External account linked"),
        "external_identities.update": qsTr("External account changed"),
        "external_identities.delete": qsTr("External account unlinked"),
        "session.login": qsTr("Signed in"),
        "session.logout": qsTr("Signed out"),
        "desktop": qsTr("Desktop"),
        "browser": qsTr("Browser"),
        "console": qsTr("Local console")
    })
    function auditTarget(id) {
        return users.find(u => u.id === id)?.username || groups.find(g => g.id === id)?.name ||
               points.find(p => p.id === id)?.name || id
    }

    property string editorKind: ""
    property var record: ({})
    property string personId: selection.user || users[0]?.id || ""
    readonly property var person: users.find(u => u.id === personId) || ({})
    readonly property var grants: (snapshot.grants || []).filter(g => g.user_id === personId)
    readonly property var events: snapshot["audit/search"] || []
    readonly property bool editing: editor.visible
    property string auditActor: ""
    property string auditStart: ""
    property string auditEnd: ""
    function edit(kind, row, button) {
        record = row || {}
        editorKind = kind
        editor.showFrom(button)
    }
    function validTime(value) { return /(?:Z|[+-]\d\d:\d\d)$/.test(value) && Number.isFinite(Date.parse(value)) }
    function roleName(user) { return user.role === "administrator" ? qsTr("Administrator") : qsTr("Operator") }
    component Line: KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; textFormat: Text.PlainText }
    component Field: ColumnLayout {
        id: field
        required property string label
        property alias text: input.text
        property alias inputName: input.objectName
        property alias echoMode: input.echoMode
        Layout.fillWidth: true; spacing: Tokens.space1
        KitLabel { text: field.label; typeSize: Tokens.textCaption; secondary: true }
        KitField { id: input; label: field.label; Layout.fillWidth: true; Layout.minimumWidth: 0 }
    }
    component Choice: KitChoice {
        Layout.fillWidth: true; Layout.maximumWidth: Tokens.scaled(260)
        Layout.minimumWidth: 0; symbol: "list-filter"
    }
    component Action: KitButton { display: AbstractButton.TextBesideIcon; enabled: form.controller.editable }
    component Divider: Rectangle { Layout.fillWidth: true; implicitHeight: Tokens.lineThin; color: Tokens.line }
    component PersonChoice: Choice {
        label: qsTr("User"); symbol: "user-round"
        model: form.choice(form.users, "username")
        currentIndex: model.findIndex(r => r.value === form.personId)
        onActivated: { form.personId = currentValue; form.selection.user = currentValue }
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: form.section === "users" || form.section === "groups"
        readonly property bool accounts: form.section === "users"
        id: directory
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            Action {
                objectName: "addAdminRecord"; primary: true; symbol: "plus"
                text: directory.accounts ? qsTr("Create user") : qsTr("New group")
                onClicked: form.edit(directory.accounts ? "user" : "group", {}, this)
            }
        }
        Repeater {
            model: directory.visible ? (directory.accounts ? form.users : form.groups) : []
            ColumnLayout {
                id: entry
                required property var modelData
                Layout.fillWidth: true; spacing: Tokens.space1
                Divider {}
                RowLayout {
                    Layout.fillWidth: true; spacing: Tokens.space2
                    Line { font.weight: Font.DemiBold; text: directory.accounts ? entry.modelData.username : entry.modelData.name }
                    KitLabel {
                        Layout.maximumWidth: form.width * 0.42
                        secondary: true; typeSize: Tokens.textControl
                        text: directory.accounts ? form.roleName(entry.modelData) + (entry.modelData.enabled ? "" : " · " + qsTr("Disabled")) :
                              qsTr("Points: %1").arg(entry.modelData.points?.length || 0)
                    }
                    KitButton {
                        text: qsTr("Edit %1").arg(entry.modelData.username || entry.modelData.name); symbol: "pencil"; enabled: form.controller.editable
                        onClicked: form.edit(directory.accounts ? "user" : "group", entry.modelData, this)
                    }
                }
            }
        }
    }
    ColumnLayout {
        Layout.fillWidth: true; visible: form.section === "grants"
        PersonChoice { objectName: "adminUser" }
        Action { text: qsTr("Grant permission"); primary: true; symbol: "plus"; enabled: form.controller.editable && !!form.personId; onClicked: form.edit("grant",form.person,this) }
        AdminDisclosure { id: rights; text: qsTr("Permissions (%1)").arg(form.grants.length); visible: form.grants.length > 0 }
        Repeater {
            model: rights.checked ? form.grants : []
            RowLayout {
                id: grant; required property var modelData
                Layout.fillWidth: true
                Line { text: form.grantName(grant.modelData) }
                KitButton { text: qsTr("Revoke permission"); enabled: form.controller.editable; onClicked: form.controller.save("grant",grant.modelData.id,{}) }
            }
        }
    }
    ColumnLayout {
        Layout.fillWidth: true; visible: form.section === "identity"
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.space2
            StatusChip { text: form.provider.enabled ? qsTr("OIDC enabled") : qsTr("OIDC disabled"); symbol: "link-2"; severity: form.provider.enabled ? StatusChip.Good : StatusChip.Neutral }
            Action { text: qsTr("Configure provider"); symbol: "settings-2"; onClicked: form.edit("provider",form.provider,this) }
        }
        Line { visible: !!form.provider.issuer; text: form.provider.issuer || ""; secondary: true }
        Divider {}
        PersonChoice {}
        Line { visible: !!form.person.subject; text: form.person.subject || "" }
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            Action { text: qsTr("Link account"); symbol: "link-2"; enabled: form.controller.editable && !!form.personId && !!form.provider.issuer; onClicked: form.edit("binding",form.person,this) }
            KitButton { text: qsTr("Unlink account"); visible: !!form.person.subject; enabled: form.controller.editable; onClicked: form.controller.save("unbind",form.personId,{}) }
        }
    }
    component EventRow: ColumnLayout {
        id: event
        required property var entry
        Layout.fillWidth: true; spacing: Tokens.space1
        Line { font.weight: Font.DemiBold; text: form.auditLabels[event.entry.action] || event.entry.action || "" }
        Line {
            secondary: true; typeSize: Tokens.textCaption
            text: [new Date(event.entry.recorded_at).toLocaleString(Qt.locale(), Locale.ShortFormat),
                event.entry.actor === "local-console" ? form.auditLabels.console : form.auditTarget(event.entry.actor),
                form.auditLabels[event.entry.client],event.entry.method].filter(Boolean).join(" · ")
        }
        Line { text: (event.entry.resource || "").split("/").map(v => form.auditTarget(v)).join(" / "); visible: !!text }
    }
    ColumnLayout {
        Layout.fillWidth: true; visible: form.section === "audit"; spacing: Tokens.space2
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            Action { text: qsTr("Filter audit"); symbol: "list-filter"; onClicked: form.edit("audit",{},this) }
            KitButton {
                visible: !!(form.auditActor || form.auditStart || form.auditEnd)
                text: qsTr("Clear filters"); enabled: form.controller.editable
                onClicked: { form.auditActor = ""; form.auditStart = ""; form.auditEnd = ""; form.controller.searchAudit("","","") }
            }
        }
        Line { visible: !(form.events.length); text: qsTr("No matching audit records") }
        Repeater { model: form.section === "audit" ? form.events.slice(0,1) : []; EventRow { required property var modelData; entry: modelData } }
        AdminDisclosure { id: auditLog; objectName: "auditHistory"; visible: form.events.length > 1; text: qsTr("Earlier events (%1)").arg(Math.max(0, form.events.length - 1)) }
        Repeater {
            model: auditLog.checked ? form.events.slice(1) : []
            ColumnLayout { required property var modelData; Layout.fillWidth: true; Divider {} EventRow { entry: parent.modelData } }
        }
    }
    AdminDrawer {
        id: editor
        workspace: form.workspace; controller: form.controller
        title: {
            switch (form.editorKind) {
            case "user": return form.record.id ? form.record.username : qsTr("Create user")
            case "group": return form.record.id ? form.record.name : qsTr("New group")
            case "grant": return qsTr("Grant permission")
            case "provider": return qsTr("Configure provider")
            case "binding": return qsTr("Link account")
            default: return qsTr("Filter audit")
            }
        }
        body: form.editorKind === "user" ? userEditor : form.editorKind === "group" ? groupEditor :
              form.editorKind === "grant" ? grantEditor : form.editorKind === "provider" ? providerEditor :
              form.editorKind === "binding" ? bindingEditor : auditEditor
    }
    Component {
        id: userEditor
        ColumnLayout {
            spacing: Tokens.space2
            Field { id: username; inputName: "adminUsername"; visible: !form.record.id; label: qsTr("Username"); Layout.maximumWidth: Tokens.scaled(260) }
            Field { id: password; inputName: "adminPassword"; visible: !form.record.id; label: qsTr("Password"); echoMode: TextInput.Password; Layout.maximumWidth: Tokens.scaled(260) }
            Choice {
                id: role; label: qsTr("Role"); symbol: "user-round"
                model: [{text:qsTr("Operator"),value:"operator"},{text:qsTr("Administrator"),value:"administrator"}]
                currentIndex: form.record.role === "administrator" ? 1 : 0
            }
            AdminCheck { id: active; visible: !!form.record.id; text: qsTr("Account enabled"); checked: !!form.record.enabled }
            KitButton {
                objectName: "saveAdminUser"; primary: true; text: form.record.id ? qsTr("Save user") : qsTr("Create user")
                enabled: form.controller.editable && (!!form.record.id || (!!username.text.trim() && !!password.text))
                onClicked: {
                    const body = form.record.id ? {enabled:active.checked} : {username:username.text.trim(),password:password.text}
                    body.role = role.currentValue
                    form.controller.save("user",form.record.id || "",body)
                    password.text = ""
                }
            }
        }
    }
    Component {
        id: groupEditor
        ColumnLayout {
            Field { id: groupName; label: qsTr("Group name"); text: form.record.name || ""; Layout.maximumWidth: Tokens.scaled(260) }
            Flow {
                Layout.fillWidth: true; spacing: Tokens.space1
                Repeater {
                    id: members; model: form.points
                    AdminCheck { required property var modelData; width: Math.min(implicitWidth,parent.width); text: modelData.name; checked: (form.record.points || []).includes(modelData.id) }
                }
            }
            KitButton {
                text: qsTr("Save group"); primary: true; enabled: form.controller.editable && !!groupName.text.trim()
                onClicked: form.controller.save("group",form.record.id || "",{name:groupName.text.trim(),points:form.points.filter((p,i) => members.itemAt(i).checked).map(p => p.id)})
            }
        }
    }
    Component {
        id: grantEditor
        ColumnLayout {
            Line { text: form.record.username || ""; font.weight: Font.DemiBold }
            Choice {
                id: target; label: qsTr("Point or group")
                model: form.points.map(p => ({text:p.name,value:"p:"+p.id})).concat(form.groups.map(g => ({text:qsTr("Group · %1").arg(g.name),value:"g:"+g.id})))
            }
            Choice { id: action; label: qsTr("Permission"); model: form.actions.map(a => ({text:a[1],value:a[0]})) }
            AdminCheck { id: limited; visible: ["view","export","export_masked"].includes(action.currentValue); onVisibleChanged: if (!visible) checked = false; text: qsTr("Limit to an interval") }
            Field { id: start; label: qsTr("Start (ISO 8601 with time zone)"); visible: limited.checked }
            Field { id: end; label: qsTr("End (ISO 8601 with time zone)"); visible: limited.checked }
            KitButton {
                primary: true; text: qsTr("Grant permission")
                enabled: form.controller.editable && !!target.currentValue && (!limited.checked || (form.validTime(start.text) && form.validTime(end.text) && Date.parse(start.text) < Date.parse(end.text)))
                onClicked: {
                    const targetKey = target.currentValue
                    const body = {user_id:form.record.id,action:action.currentValue}
                    body[targetKey.startsWith("g:") ? "group_id" : "point_id"] = targetKey.slice(2)
                    if (limited.checked) body.interval = {start:new Date(start.text).toISOString(),end:new Date(end.text).toISOString()}
                    form.controller.save("grant","",body)
                }
            }
        }
    }
    Component {
        id: providerEditor
        ColumnLayout {
            AdminCheck { id: oidc; text: qsTr("Enable OpenID Connect"); checked: !!form.provider.enabled }
            Field { id: issuer; label: qsTr("Issuer URL"); text: form.provider.issuer || "" }
            Field { id: client; label: qsTr("Client ID"); text: form.provider.client_id || ""; Layout.maximumWidth: Tokens.scaled(260) }
            Field { id: secret; label: qsTr("Client secret"); echoMode: TextInput.Password }
            Field { id: acr; label: qsTr("Administrator ACR"); text: form.provider.admin_acr || ""; Layout.maximumWidth: Tokens.scaled(150) }
            KitButton {
                text: qsTr("Save provider"); primary: true; enabled: form.controller.editable
                onClicked: {
                    const body = {enabled:oidc.checked,issuer:issuer.text.trim(),client_id:client.text.trim(),admin_acr:acr.text.trim()}
                    if (secret.text) body.client_secret = secret.text
                    form.controller.save("provider","",body); secret.text = ""
                }
            }
        }
    }
    Component {
        id: bindingEditor
        ColumnLayout {
            Line { text: form.record.username || ""; font.weight: Font.DemiBold }
            Line { secondary: true; text: form.provider.issuer || "" }
            Field { id: subject; label: qsTr("Corporate subject"); text: form.record.subject || "" }
            KitButton {
                text: qsTr("Link account"); primary: true; enabled: form.controller.editable && !!subject.text.trim()
                onClicked: form.controller.save("bind",form.record.id,{issuer:form.provider.issuer,subject:subject.text.trim()})
            }
        }
    }
    Component {
        id: auditEditor
        ColumnLayout {
            Choice {
                id: actor; label: qsTr("User")
                model: [{text:qsTr("All users"),value:""}].concat(form.choice(form.users,"username"))
                currentIndex: Math.max(0, model.findIndex(row => row.value === form.auditActor))
            }
            Field { id: since; label: qsTr("From (ISO 8601 with time zone)"); text: form.auditStart }
            Field { id: until; label: qsTr("Until (ISO 8601 with time zone)"); text: form.auditEnd }
            KitButton {
                text: qsTr("Search audit"); primary: true
                enabled: form.controller.editable && (!since.text || form.validTime(since.text)) && (!until.text || form.validTime(until.text)) &&
                         (!since.text || !until.text || Date.parse(since.text) < Date.parse(until.text))
                onClicked: {
                    form.auditActor = actor.currentValue || ""; form.auditStart = since.text; form.auditEnd = until.text
                    form.controller.searchAudit(form.auditActor,form.auditStart,form.auditEnd)
                    editor.close()
                }
            }
        }
    }
}

