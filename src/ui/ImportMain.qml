import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
ApplicationWindow {
    id: window
    readonly property var workflowBackend: workflow
    Theme { id: theme; objectName: "applicationTheme" }
    color: theme.window
    palette.window: theme.window
    palette.windowText: theme.text
    palette.base: theme.surface
    palette.alternateBase: theme.alternate
    palette.text: theme.text
    palette.button: theme.button
    palette.buttonText: theme.text
    palette.brightText: theme.text
    palette.highlight: theme.highlight
    palette.highlightedText: theme.highlightedText
    palette.placeholderText: theme.muted
    palette.mid: theme.border
    palette.dark: theme.border
    // Basic menus and delegates paint these roles behind their selection text.
    palette.light: theme.selection
    palette.midlight: theme.selectionPressed
    palette.shadow: theme.window
    palette.toolTipBase: theme.surface
    palette.toolTipText: theme.text
    palette.link: theme.focus
    palette.linkVisited: theme.focus
    palette.accent: theme.focus
    palette.disabled.windowText: theme.disabled
    palette.disabled.text: theme.disabled
    palette.disabled.buttonText: theme.disabled
    palette.disabled.highlightedText: theme.disabled
    DropArea {
        id:statementWindowDrop;objectName:"statementWindowDrop";anchors.fill:parent;z:-1;keys:["text/uri-list"]
        onDropped:function(drop){acceptStatementDrop(drop,"")}
    }
    // The header Help action never accepts/rejects the dialog or takes pointer
    // focus from an editor. Keyboard users can still Tab to it.
    // Enabled commands use the normal text colour. Disabled commands use the
    // disabled colour and do not highlight. The menu bar and the other context
    // menus share this with the ledger menu.
    component LedgerMenuItem: MenuItem {
        id: menuItem
        objectName:subMenu?"ledgerSubmenu_"+subMenu.objectName:""
        hoverEnabled: enabled
        palette.windowText: enabled ? theme.text : theme.disabled
        palette.disabled.windowText: theme.disabled
        background: Rectangle {
            implicitWidth:200;implicitHeight:40
            x:1;y:1;width:menuItem.width-2;height:menuItem.height-2
            color:menuItem.enabled && (menuItem.highlighted || menuItem.down)?theme.selection:"transparent"
            border.color:theme.border
            border.width:menuItem.enabled && menuItem.highlighted && Qt.styleHints.accessibility.contrastPreference===Qt.HighContrast?1:0
        }
    }
    component HelpDialog: Dialog {
        id: dialog
        required property string helpTarget
        header: RowLayout {
            spacing: 12
            Label {
                text: dialog.title; textFormat: Text.PlainText
                font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true
                Layout.margins: 12
            }
            Button {
                objectName: dialog.objectName + "Help"
                text: "Help"; focusPolicy: Qt.TabFocus; Layout.rightMargin: 12
                onClicked: window.openContextHelp(dialog.helpTarget)
            }
        }
    }
    component UsableScrollBar: ScrollBar {
        id:bar;z:10;policy:ScrollBar.AsNeeded;interactive:true;minimumSize:0.08
        implicitWidth:16;implicitHeight:16;padding:2
        contentItem:Rectangle {visible:bar.size>0 && bar.size<0.999;implicitWidth:12;implicitHeight:12;radius:6;color:bar.pressed?theme.scrollPressed:bar.hovered?theme.scrollHover:theme.scrollThumb}
        background:Rectangle {color:theme.scrollTrack;radius:8;visible:bar.size>0 && bar.size<0.999}
    }
    component UsableScrollView: ScrollView {
        id:view
        ScrollBar.vertical:UsableScrollBar {
            parent:view;x:view.mirrored?0:view.width-width;y:view.topPadding;height:view.availableHeight
        }
        ScrollBar.horizontal:UsableScrollBar {
            parent:view;x:view.leftPadding;y:view.height-height;width:view.availableWidth
        }
    }
    // Full cell text, kept plain so a payee cannot be read as markup.
    // Newlines come from wrappedTip so a long value stays on the screen.
    component PlainTip: ToolTip {
        id:tip
        delay:350;padding:6
        contentItem:Text {
            text:tip.text;font:tip.font;wrapMode:Text.Wrap;textFormat:Text.PlainText;color:tip.palette.toolTipText
        }
    }
    component UsableComboBox: ComboBox {
        id:combo
        property real popupPreferredWidth: 180
        property bool typeAheadEnabled: false
        Keys.onPressed: function(event) { menu.handleTypeAheadKey(event) }
        onHighlightedIndexChanged: if (typeAheadEnabled && menu) menu.typeAheadIndex = -1
        delegate: ItemDelegate {
            required property var model
            required property int index
            objectName: "comboChoice_" + index
            width: ListView.view.width
            text: model[combo.textRole]
            contentItem: Label {
                text: parent.text; textFormat: Text.PlainText
                color: parent.enabled ? theme.text : theme.disabled
                font: parent.font
                verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
            }
            font.weight: combo.currentIndex === index ? Font.DemiBold : Font.Normal
            highlighted: (combo.typeAheadEnabled ? menu.currentIndex : combo.highlightedIndex) === index
            hoverEnabled: combo.hoverEnabled
        }
        popup:Popup {
            onVisibleChanged: {
                window.diagnosticModalChanged(29, visible)
                if (combo.typeAheadEnabled && !visible) {
                    menu.clearPrefix()
                    menu.typeAheadIndex = -1
                }
            }
            y:combo.height;width:Math.min(window.width-40,Math.max(combo.width,combo.popupPreferredWidth));padding:4
            x:Math.min(0,window.width-20-combo.mapToItem(window.contentItem,0,0).x-width)
            height:Math.min(320,menu.contentHeight+8)
            contentItem:ListView {
                id:menu;clip:true;implicitHeight:contentHeight;model:combo.popup.visible?combo.delegateModel:null
                currentIndex:typeAheadIndex>=0?typeAheadIndex:combo.highlightedIndex
                boundsBehavior:Flickable.StopAtBounds
                Binding on highlightMoveDuration {
                    when: combo.typeAheadEnabled
                    value: 0
                }
                ScrollBar.vertical:UsableScrollBar {objectName:"comboScrollBar"}

                // The combo box exposes its popup highlight as read-only.
                property int typeAheadIndex: -1
                property string prefix: ""
                property double lastLetterTime: 0
                function clearPrefix() {
                    prefix = ""
                    lastLetterTime = 0
                }
                Keys.onPressed: function(event) { handleTypeAheadKey(event) }
                function handleTypeAheadKey(event) {
                    if (!combo.typeAheadEnabled || !combo.popup.visible)
                        return
                    if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
                        return
                    if (/^[a-zA-Z]$/.test(event.text)) {
                        event.accepted = true
                        if (event.isAutoRepeat)
                            return
                        const now = Date.now()
                        // Check on keypress so the reset is independent of frame timing.
                        if (now - lastLetterTime >= 600 || now < lastLetterTime)
                            clearPrefix()
                        lastLetterTime = now
                        prefix += event.text.toUpperCase()
                        const match = combo.find(prefix, Qt.MatchStartsWith)
                        if (match >= 0)
                            typeAheadIndex = match
                    } else if (event.key === Qt.Key_Up || event.key === Qt.Key_Down
                               || event.key === Qt.Key_Home || event.key === Qt.Key_End) {
                        clearPrefix()
                        if (typeAheadIndex < 0)
                            return
                        if (event.key === Qt.Key_Home)
                            typeAheadIndex = 0
                        else if (event.key === Qt.Key_End)
                            typeAheadIndex = combo.count - 1
                        else
                            typeAheadIndex = Math.max(0, Math.min(combo.count - 1,
                                typeAheadIndex + (event.key === Qt.Key_Down ? 1 : -1)))
                        event.accepted = true
                    } else if (typeAheadIndex >= 0 && (event.key === Qt.Key_Return
                               || event.key === Qt.Key_Enter || event.key === Qt.Key_Space)) {
                        event.accepted = true
                        combo.currentIndex = typeAheadIndex
                        combo.popup.close()
                        combo.activated(combo.currentIndex)
                    }
                }
            }
        }
    }
    component DateFormatSelector: ColumnLayout {
        id:selector
        required property string comboName
        required property string customName
        readonly property var presets: ["YYYY-MM-DD","YYYYMMDD","DD-MM-YYYY","DD/MM/YYYY","MM-DD-YYYY","MM/DD/YYYY","Custom…"]
        readonly property int customIndex: presets.length-1
        readonly property string format: choices.currentIndex===customIndex?custom.text:choices.currentText
        readonly property string example: workflow.dateFormatExample(format)
        signal edited()
        function setFormat(value) {
            const index=presets.indexOf(value)
            choices.currentIndex=index>=0?index:customIndex
            custom.text=value
        }
        Label {text:"Date format"}
        UsableComboBox {
            id:choices;objectName:selector.comboName;Layout.preferredWidth:230
            model:selector.presets;Accessible.name:"Date format"
            onActivated:{if(currentIndex!==selector.customIndex)custom.text=currentText;selector.edited()}
        }
        NavigableTextField {
            id:custom;objectName:selector.customName;visible:choices.currentIndex===selector.customIndex
            text:"YYYY-MM-DD";placeholderText:"YYYY-MM-DD";maximumLength:10;Accessible.name:"Custom date format"
            onTextEdited:selector.edited()
        }
        Label {
            text:selector.example?"Example "+selector.example:"Use YYYY, MM and DD once each, with -, /, . or no separator."
            wrapMode:Text.Wrap;Layout.fillWidth:true
        }
    }
    width: 1440; height: 850; minimumWidth:720; minimumHeight:560; visible: false
    title: s.active ? "iSpentIt — "+s.displayPath : "iSpentIt"

    property var diagnosticModalStack: []
    function diagnosticModalChanged(code,opened) {
        if(!workflow.diagnosticsEnabled)return
        let next=diagnosticModalStack.filter(function(value){return value!==code})
        if(opened)next.push(code)
        diagnosticModalStack=next
    }
    Connections {target:diagnosticFileMenu;function onVisibleChanged(){window.diagnosticModalChanged(0,diagnosticFileMenu.visible)}}
    Connections {target:ledgerContext;function onVisibleChanged(){window.diagnosticModalChanged(5,ledgerContext.visible)}}
    Connections {target:accountContext;function onVisibleChanged(){window.diagnosticModalChanged(6,accountContext.visible)}}
    Connections {target:overwriteDialog;function onVisibleChanged(){window.diagnosticModalChanged(7,overwriteDialog.visible)}}
    Connections {target:openDialog;function onVisibleChanged(){window.diagnosticModalChanged(8,openDialog.visible)}}
    Connections {target:createDialog;function onVisibleChanged(){window.diagnosticModalChanged(9,createDialog.visible)}}
    Connections {target:importMapping;function onVisibleChanged(){window.diagnosticModalChanged(10,importMapping.visible)}}
    Connections {target:importDialog;function onVisibleChanged(){window.diagnosticModalChanged(11,importDialog.visible)}}
    Connections {target:unsaved;function onVisibleChanged(){window.diagnosticModalChanged(13,unsaved.visible)}}
    Connections {target:changePreview;function onVisibleChanged(){window.diagnosticModalChanged(14,changePreview.visible)}}
    Connections {target:mergePreview;function onVisibleChanged(){window.diagnosticModalChanged(15,mergePreview.visible)}}
    Connections {target:bulkDialog;function onVisibleChanged(){window.diagnosticModalChanged(16,bulkDialog.visible)}}
    Connections {target:reapplyDialog;function onVisibleChanged(){window.diagnosticModalChanged(17,reapplyDialog.visible)}}
    Connections {target:matchedRuleDialog;function onVisibleChanged(){window.diagnosticModalChanged(19,matchedRuleDialog.visible)}}
    Connections {target:categoryContext;function onVisibleChanged(){window.diagnosticModalChanged(20,categoryContext.visible)}}
    Connections {target:categoryPicker;function onVisibleChanged(){window.diagnosticModalChanged(21,categoryPicker.visible)}}
    Connections {target:renameDialog;function onVisibleChanged(){window.diagnosticModalChanged(22,renameDialog.visible)}}
    Connections {target:deleteAccountDialog;function onVisibleChanged(){window.diagnosticModalChanged(23,deleteAccountDialog.visible)}}
    Connections {target:correctOpeningDialog;function onVisibleChanged(){window.diagnosticModalChanged(24,correctOpeningDialog.visible)}}
    Connections {target:currencyDialog;function onVisibleChanged(){window.diagnosticModalChanged(25,currencyDialog.visible)}}
    Connections {target:mappedTransferConfirm;function onVisibleChanged(){window.diagnosticModalChanged(28,mappedTransferConfirm.visible)}}
    Connections {target:acceptanceDialog;function onVisibleChanged(){window.diagnosticModalChanged(28,acceptanceDialog.visible)}}
    Connections {target:discardDialog;function onVisibleChanged(){window.diagnosticModalChanged(27,discardDialog.visible)}}
    // Diagnostics publishes only this explicit semantic allowlist, at <=10 Hz.
    Label {z:1000;anchors.right:parent.right;anchors.top:parent.top;text:"Diagnostics enabled";visible:workflow.diagnosticsEnabled;color:theme.warning}
    Label {
        objectName: "helpLoadError"; z: 1000
        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 16
        visible: text.length > 0; text: helpLoadError; color: theme.error
        background: Rectangle { color: theme.surface; border.color: theme.error; anchors.fill: parent; anchors.margins: -8 }
    }
    property bool diagnosticSearchValid: true
    Connections {target:workflow;function onCompleted(action,success){if(action==="query")window.diagnosticSearchValid=success}}
    function publishDiagnostics() {
        let modals=0
        if(diagnosticFileMenu.visible) modals+=Math.pow(2,0)
        if(ledgerContext.visible) modals+=Math.pow(2,5)
        if(accountContext.visible) modals+=Math.pow(2,6)
        if(overwriteDialog.visible) modals+=Math.pow(2,7)
        if(openDialog.visible) modals+=Math.pow(2,8)
        if(createDialog.visible) modals+=Math.pow(2,9)
        if(importMapping.visible) modals+=Math.pow(2,10)
        if(importDialog.visible) modals+=Math.pow(2,11)
        // Bit 2 is unused. It belonged to the removed Transfers panel.
        // Bit 12 is unused. It belonged to the removed backup dialog.
        if(unsaved.visible) modals+=Math.pow(2,13)
        if(changePreview.visible) modals+=Math.pow(2,14)
        if(mergePreview.visible) modals+=Math.pow(2,15)
        if(bulkDialog.visible) modals+=Math.pow(2,16)
        if(reapplyDialog.visible) modals+=Math.pow(2,17)
        if(matchedRuleDialog.visible) modals+=Math.pow(2,19)
        if(categoryContext.visible) modals+=Math.pow(2,20)
        if(categoryPicker.visible) modals+=Math.pow(2,21)
        if(renameDialog.visible) modals+=Math.pow(2,22)
        if(deleteAccountDialog.visible) modals+=Math.pow(2,23)
        if(correctOpeningDialog.visible) modals+=Math.pow(2,24)
        if(currencyDialog.visible) modals+=Math.pow(2,25)
        if(discardDialog.visible) modals+=Math.pow(2,27)
        if(acceptanceDialog.visible || mappedTransferConfirm.visible || reviewDifference.visible || reviewSurvivor.visible || reviewSourceDialog.visible || statusDetails.visible || statusExplanationDialog.visible) modals+=Math.pow(2,28)
        if(manualTransferConfirmation.visible) modals+=Math.pow(2,30)
        let pending=(startupPending?1:0)+(pendingAction?2:0)+(pendingSearch?4:0)+(pendingAccountNavigation?8:0)+(pendingCounterpart?16:0)+((ledgerViewRestore || reviewViewRestoring)?32:0)+(closingRequested?64:0)+(guardHandoff?128:0)+(workflow.busy?256:0)+(probeTimer.running?512:0)
        let observedList=currentPage==="review"?reviewQuestions:ledger
        let first=currentPage==="review"?reviewVisibleIndex():observedList.indexAt(1,observedList.contentY+1)
        let last=observedList.indexAt(1,observedList.contentY+observedList.height-1)
        let count=0
        for(let i=0;i<observedList.contentItem.children.length;i++)if(observedList.contentItem.children[i].hasOwnProperty(currentPage==="review"?"modelData":"record"))count++
        // Keep the removed projected-toggle slot reserved for stable diagnostic bit indices.
        let controls=[search,null,editDate,editPayee,editMemo,editTotal,catalogSearch,ruleLabel,ruleExpression,location,unlockPassword]
        let visibleControls=0,enabledControls=0,focusRole=0
        for(let i=0;i<controls.length;i++){
            if(!controls[i])continue
            if(controls[i].visible)visibleControls+=Math.pow(2,i)
            if(controls[i].enabled)enabledControls+=Math.pow(2,i)
            if(controls[i].activeFocus)focusRole=i+1
        }
        workflow.observeUi({modalStack:diagnosticModalStack,editorKind:currentPage==="rules"?3:currentPage==="categories"?2:(editEnabled || transferDateOnly)?1:0,focusRole:focusRole,visibleControls:visibleControls,enabledControls:enabledControls,generation:workflow.diagnosticGeneration,surface:s.active?currentPage:settingUp?"setup":s.unlockRequired?"unlock":"welcome",modals:modals,pending:pending,
          sidebar:sidebarVisible,dirty:dirty||categoryDirty||rulesDirty,search:search.text.length>0,searchValid:diagnosticSearchValid,
          first:first,last:last,delegates:count,selectedVisible:!!ledger.currentItem && ledger.currentItem.y>=ledger.contentY && ledger.currentItem.y<ledger.contentY+ledger.height,
          ready:modals!==0 || (pending===0 && (!s.active || (currentPage!=="ledger" && currentPage!=="review") || observedList.count===0 || first>=0)),nativeExposed:false,
          blockers:(s.importBlockers||[]).length,blockersTotal:s.importBlockerCount||0})
    }
    Timer {interval:100;repeat:true;running:workflow.diagnosticsEnabled;onTriggered:window.publishDiagnostics()}
    property var s: workflow.state
    property bool startupPending: false
    property var editMenuFocus: null
    Action {
        id:settingsAction
        text:"Settings"
        shortcut:StandardKey.Preferences
        enabled:!!s.active && !workflow.busy
        onTriggered:navigate("settings")
    }
    menuBar: MenuBar {
        Menu {
            id:diagnosticFileMenu
            title: "File"
            LedgerMenuItem {objectName:"fileReportPdf";text:"Save report as PDF…";enabled:reportsWorkspace.canSavePdf;onTriggered:reportsWorkspace.savePdf()}
            LedgerMenuItem {objectName:"fileQifExport";text:"QIF Export…";enabled:window.fileExchangeEnabled;onTriggered:guard(function(){workflow.command("exchange_qif_prepare")})}
            LedgerMenuItem {objectName:"fileISpentItExport";text:"iSpentIt Export…";enabled:window.fileExchangeEnabled;onTriggered:guard(function(){definitionExportDialog.open()})}
            LedgerMenuItem {objectName:"fileISpentItImport";text:"iSpentIt Import…";enabled:window.fileExchangeEnabled;onTriggered:guard(function(){exchangeOpenDialog.open()})}
            MenuSeparator {}
            LedgerMenuItem {objectName:"fileSettings";action:settingsAction}
            LedgerMenuItem {
                objectName: "fileCloseDataset";text: "Close file"
                enabled: !!s.active && !workflow.busy
                onTriggered: guard(function(){workflow.command("close")})
            }
        }
        Menu {
            title:"Edit";objectName:"editMenu"
            onAboutToShow: editMenuFocus=window.activeFocusItem
            onClosed: Qt.callLater(function(){if(editMenuFocus)editMenuFocus.forceActiveFocus();editMenuFocus=null})
            LedgerMenuItem {
                objectName:"editUndo"
                readonly property var editor:editMenuFocus || window.activeFocusItem
                readonly property bool textEditing:window.usesTextUndo(editor)
                text:"Undo"+(!textEditing && s.actionUndo && s.actionUndo.label?" "+s.actionUndo.label:"")
                enabled:!workflow.busy && (textEditing?editor.canUndo:!!s.canUndoAction)
                onTriggered:{if(textEditing)editor.undo();else undoEdit()}
            }
            LedgerMenuItem {
                objectName:"editRedo"
                readonly property var editor:editMenuFocus || window.activeFocusItem
                readonly property bool textEditing:window.usesTextUndo(editor)
                text:"Redo"+(!textEditing && s.actionRedo && s.actionRedo.label?" "+s.actionRedo.label:"")
                enabled:!workflow.busy && (textEditing?editor.canRedo:!!s.canRedoAction)
                onTriggered:{if(textEditing)editor.redo();else redoEdit()}
            }
        }
        Menu {
            id: helpMenu; objectName: "helpMenu"
            title: "Help"
            onAboutToShow: {
                helpMenuReturnItem = window.activeFocusItem
                helpMenuTracking = true
            }
            onClosed: Qt.callLater(function() {
                if (!aboutWindow.visible && !(helpWindowInstance && helpWindowInstance.visible)) {
                    if (helpMenuReturnItem) helpMenuReturnItem.forceActiveFocus()
                }
                helpMenuTracking = false
                helpMenuReturnItem = null
            })
            LedgerMenuItem { objectName: "openAbout"; text: "About iSpentIt"; enabled: !rulesLeaving && !reportsWorkspace.leaving; onTriggered: window.openAbout() }
            LedgerMenuItem { objectName: "openHelp"; text: "iSpentIt Help"; onTriggered: openHelp() }
            LedgerMenuItem { objectName: "openScreenHelp"; text: "Help for this screen"; onTriggered: openContextHelp(screenHelpTarget()) }
        }
    }
    Shortcut { sequences: [StandardKey.HelpContents]; context: Qt.ApplicationShortcut; enabled: !rulesLeaving && !reportsWorkspace.leaving; onActivated: openContextHelp(screenHelpTarget()) }
    property var selected: s.selected || ({})
    property bool processingIncomplete: !!s.pending && !!s.pending.processingIncomplete
    // View state belongs to occurrence identities, never recycled delegates.
    property var splitViews: ({})
    function splitKey(record) { return JSON.stringify([record.batch, record.ordinal]) }
    function toggleSplits(record) {
        let next=Object.assign({},splitViews)
        let key=splitKey(record)
        if(next[key]) delete next[key]; else next[key]=true
        splitViews=next
    }
    property var accountSearchReturn: null
    property var reportSearchReturn: null
    readonly property var searchReturn: s.reportLedgerActive ? reportSearchReturn : accountSearchReturn
    function setSearchReturn(value) {
        if (s.reportLedgerActive) reportSearchReturn=value
        else accountSearchReturn=value
    }
    property var pendingSearch: null
    property string appliedFilter: ""
    function transferCommand(action, args) {
        let request=Object.assign({},args)
        request.sequence=s.transferSequence
        request.operation=workflow.newIdentity()
        guard(function(){workflow.command(action,request)})
    }
    property var pendingCounterpart: null
    property var accountViewports: ({})
    function rememberAccountViewport() {
        if(currentPage!=="ledger" || !s.accountId || ledger.count===0)return
        let first=ledger.indexAt(1,ledger.contentY+1)
        if(first<0)first=0
        let item=ledger.itemAtIndex(first)
        let views=Object.assign({},accountViewports)
        views[s.accountId]={anchor:workflow.rowIdentity(first),index:first,offset:item?ledger.contentY-item.y:0,
            horizontal:ledgerScroll.contentItem.contentX}
        accountViewports=views
    }
    function ledgerTransfer(record, split) {
        let links=(s.transferNavigation||{})[record.batch+":"+record.ordinal]||{}
        return split ? links[split.allocationId]||null : null
    }
    function firstLedgerTransfer(record) {
        for(const split of record.splits) {
            const destination=ledgerTransfer(record,split)
            if(destination)return destination
        }
        return null
    }
    component LedgerAction: Button {
        id: action
        property int textAlignment: Text.AlignHCenter
        hoverEnabled: true
        padding: 4
        contentItem: Label {
            text: action.text; textFormat: Text.PlainText; font: action.font
            color: action.enabled ? theme.text : theme.disabled
            horizontalAlignment: action.textAlignment
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: 3
            color: action.down ? theme.selectionPressed : action.hovered ? theme.selection : "transparent"
            border.width: action.visualFocus ? 1 : 0
            border.color: theme.focus
        }
    }
    component TransferArrow: LedgerAction {
        property var destination: null
        visible: !!destination
        width:28;height:28;padding:2
        text:destination?destination.arrow:""
        enabled:!!destination && !workflow.busy
        Accessible.name:destination?destination.description:""
        ToolTip.visible:hovered
        ToolTip.text:destination?destination.description:""
        onClicked:window.showCounterpart(destination)
    }
    function showCounterpart(item, editDateOnArrival) {
        guard(function(){
            rememberAccountViewport()
            pendingCounterpart={batch:item.counterpartBatch,ordinal:item.counterpartOrdinal,editDate:!!editDateOnArrival}
            workflow.command("select_account",{id:item.counterpartAccount,reveal:true,batch:item.counterpartBatch,ordinal:item.counterpartOrdinal})
        })
    }
    property var pendingReviewResume: null
    function reviewIssueEnabled(issue) {
        return !workflow.busy && (issue.issueAction==="inspect" || issue.issueAction==="source" ||
            issue.issueAction==="categories" || !(s.archivedAccounts||[]).some(account=>account.id===issue.account))
    }
    function openReviewIssue(issue) {
        if(!reviewIssueEnabled(issue))return
        switch(issue.issueAction) {
        case "categories": showImportCategories(issue.categorySource); break
        case "resume":
            guard(function(){
                const request={batch:issue.batch,revision:issue.revision}
                if(issue.account===s.accountId)workflow.command("resume",request)
                else {
                    pendingReviewResume=request
                    rememberAccountViewport()
                    workflow.command("select_account",{id:issue.account})
                }
            })
            break
        case "source":
            workflow.command("evidence",{account:issue.account,batch:issue.batch,ordinal:issue.ordinal})
            break
        case "inspect":
        case "repair":
        case "duplicate":
            inspectReviewTransaction(issue,true)
            break
        }
    }
    function sortedCategories(rows, order) {
        return rows.slice().sort(function(a,b){
            if(!!a.account!==!!b.account)return a.account?1:-1
            let nameOrder=a.path.toLowerCase().localeCompare(b.path.toLowerCase()) || a.id.localeCompare(b.id)
            if(a.account)return nameOrder
            if(!!a.income!==!!b.income)return a.income?1:-1
            if(order==="added") {
                // Decimal strings preserve the full stored 64-bit revision range.
                return a.createdOrder.length-b.createdOrder.length || a.createdOrder.localeCompare(b.createdOrder) || a.id.localeCompare(b.id)
            }
            return order==="descending"?-nameOrder:nameOrder
        })
    }
    FontMetrics {id:categoryFontMetrics;font:window.font}
    readonly property real categoryChoiceRowHeight: Math.ceil(categoryFontMetrics.height) + 2
    readonly property real categorySelectorWidth: {
        let width=240
        for(let c of (s.categories||[]).concat(s.accountCategories||[]))
            if(!c.deleted)width=Math.max(width,categoryFontMetrics.advanceWidth(c.path+(c.account?" [Account]":""))+64)
        return Math.ceil(width)
    }
    readonly property var ledgerCategoryChoices: [{id:"",path:"Uncategorized"}].concat(sortedCategories((s.categories||[]).concat(s.accountCategories||[]).filter(function(c){return c.assignable || (c.account && !c.archived)})).map(function(c){return c.account?{id:c.id,accountId:c.accountId,path:c.path+" [Account]",account:true}:c}))
    property var pendingLedgerCategory: null
    function applyLedgerCategory(choice, allocation) {
        guard(function(){
            captureLedgerView("category")
            workflow.command(choice.account?"assign_transfer_batch":"release_transfer_batch",{destination:choice.accountId||"",category:choice.id,allocation:allocation||"",sequence:s.transferSequence})
        })
    }
    function chooseLedgerCategory(choice) {
        if(workflow.busy || s.readOnly || !(s.selectionCount>0))return
        const rows=s.selection||[]
        ledgerCategoryMenu.close();ledgerContext.close()
        if(rows.some(function(row){return (row.splits||[]).length!==1})) {
            pendingLedgerCategory=choice
            bulkCategoryDialog.open()
        } else applyLedgerCategory(choice,rows.length===1?rows[0].splits[0].allocationId:"")
    }
    HelpDialog {
        helpTarget: "help:organize-categories#change-selected-transactions"
        id:bulkCategoryDialog;objectName:"bulkCategoryDialog";title:"Choose split";modal:true;anchors.centerIn:parent;width:Math.min(600,window.width-40);standardButtons:Dialog.Cancel
        readonly property var rows:s.selection||[]
        contentItem:ColumnLayout {
            Label {text:bulkCategoryDialog.rows.length===1?"Choose the split to change.":"Select one split transaction at a time to change its category.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Repeater {
                model:bulkCategoryDialog.rows.length===1?(bulkCategoryDialog.rows[0].splits||[]):[]
                delegate:Button {
                    required property var modelData
                    required property int index
                    objectName:"ledgerCategorySplit_"+index
                    text:modelData.transferLabel;Layout.fillWidth:true
                    onClicked:{const choice=pendingLedgerCategory;pendingLedgerCategory=null;bulkCategoryDialog.close();applyLedgerCategory(choice,modelData.allocationId)}
                }
            }
        }
    }
    property var selectedEditRequest: null
    property bool restoringSelection: false
    property bool settingMemo: false
    property int selectedMemoCount: 0
    readonly property int selectedEditCount:selectedEditRequest?selectedEditRequest.selected.length:0
    function memoHasText(value) {return /[^\t\n\r\v\f ]/.test(value||"")}
    function selectedMemoMessage() {
        const count=selectedEditCount
        const existing=selectedMemoCount
        let message="Enter a memo for "+count+" selected "+(count===1?"transaction.":"transactions.")
        if(existing>0) message+=" "+existing+" of "+count+" already "+(existing===1?"has":"have")+" a memo."
        if(overwriteMemos.checked && !memoHasText(selectedMemo.text)) message+=existing===1?" This clears that memo.":" This clears those memos."
        return message
    }
    function selectedMemoCanConfirm() {
        if(workflow.busy) return false
        if(!settingMemo) return true
        if(memoHasText(selectedMemo.text)) return overwriteMemos.checked || selectedMemoCount<selectedEditCount
        return overwriteMemos.checked && selectedMemoCount>0
    }
    function editSelectedTransactions(restore) {
        const rows=(s.selection||[]).map(function(r){return {batch:r.batch,ordinal:r.ordinal,payee:r.payee}})
        if(!rows.length || workflow.busy || s.readOnly)return
        ledgerContext.close()
        guard(function(){
            restoringSelection=restore
            settingMemo=false
            selectedEditRequest={selected:rows,account:s.accountId,generation:s.ledgerEditGeneration}
            selectedPayee.text=rows.every(r=>r.payee===rows[0].payee)?rows[0].payee:""
            selectedEditDialog.open()
            if(!restore)selectedPayee.forceActiveFocus()
        })
    }
    function editSelectedMemos() {
        const rows=(s.selection||[]).map(function(r){return {batch:r.batch,ordinal:r.ordinal,memo:r.memo||""}})
        if(!rows.length || workflow.busy || s.readOnly)return
        ledgerContext.close()
        guard(function(){
            restoringSelection=false
            settingMemo=true
            selectedEditRequest={selected:rows,account:s.accountId,generation:s.ledgerEditGeneration}
            selectedMemoCount=rows.filter(function(r){return memoHasText(r.memo)}).length
            const agreed=rows.every(function(r){return r.memo===rows[0].memo})
            selectedMemo.text=agreed && memoHasText(rows[0].memo)?rows[0].memo:""
            overwriteMemos.checked=false
            selectedEditDialog.open()
            selectedMemo.forceActiveFocus()
        })
    }
    function applySelectedEdit() {
        if(!selectedEditRequest || !selectedMemoCanConfirm())return
        const request=selectedEditRequest
        let action="rename_payee_selection"
        if(restoringSelection) action="restore_imported_selection"
        else if(settingMemo) {
            action="set_memo_selection"
            request.memo=memoHasText(selectedMemo.text)?selectedMemo.text:""
            request.overwriteMemo=overwriteMemos.checked
        } else request.payee=selectedPayee.text
        captureLedgerView("selected-edit")
        selectedEditDialog.close()
        ledger.forceActiveFocus()
        workflow.command(action,request)
    }
    HelpDialog {
        helpTarget: restoringSelection ? "help:add-correct-transactions#compare-with-the-imported-transaction" : "help:add-correct-transactions#change-a-selection-or-delete-entries"
        id:selectedEditDialog;objectName:"selectedEditDialog";modal:true;anchors.centerIn:parent;width:Math.min(560,window.width-40)
        title:settingMemo?"Set memo":restoringSelection?"Restore imported values?":"Rename payee"
        contentItem:ColumnLayout {
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:settingMemo?selectedMemoMessage():restoringSelection?
                "Restore imported values for "+selectedEditCount+" selected "+(selectedEditCount===1?"transaction":"transactions")+"? This replaces their current dates, amounts, payees, memos, and splits/categories.":
                "Enter a payee name for "+selectedEditCount+" selected "+(selectedEditCount===1?"transaction.":"transactions.")}
            NavigableTextField {id:selectedPayee;objectName:"selectedPayee";visible:!restoringSelection && !settingMemo;Layout.fillWidth:true;Accessible.name:"New payee name";onAccepted:applySelectedEdit()}
            NavigableTextField {id:selectedMemo;objectName:"selectedMemo";visible:settingMemo;Layout.fillWidth:true;Accessible.name:"New memo";onAccepted:if(selectedMemoCanConfirm())applySelectedEdit()}
            CheckBox {id:overwriteMemos;objectName:"overwriteExistingMemos";visible:settingMemo && selectedMemoCount>0;Layout.fillWidth:true;text:"Overwrite "+selectedMemoCount+" existing memo"+(selectedMemoCount===1?"":"s")}
        }
        footer:DialogButtonBox {
            Button {objectName:"cancelSelectedEdit";text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:selectedEditDialog.close()}
            Button {objectName:"confirmSelectedEdit";text:settingMemo?(overwriteMemos.checked && !memoHasText(selectedMemo.text)?(selectedMemoCount===1?"Clear memo":"Clear memos"):"Set memo"):restoringSelection?"Restore":"Rename";enabled:selectedMemoCanConfirm();DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole;onClicked:applySelectedEdit()}
        }
    }
    Dialog {
        id:removePasswordDialog;objectName:"removePasswordDialog";modal:true;anchors.centerIn:parent;width:Math.min(480,window.width-40)
        title:"Remove password protection?"
        contentItem:Label {text:"Anyone who has this file will be able to open it without a password.";wrapMode:Text.Wrap;textFormat:Text.PlainText}
        footer:DialogButtonBox {
            alignment:Qt.AlignRight;spacing:8
            Button {objectName:"cancelRemovePassword";text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:removePasswordDialog.close()}
            Button {objectName:"confirmRemovePassword";text:"Remove password protection";DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole;onClicked:{removePasswordDialog.close();workflow.command("change_password",{current:currentPassword.text,password:"",confirmation:"",remove:true})}}
        }
    }
    property string pendingUnmergeNotice:""
    Dialog {
        id:unmergeConfirm;objectName:"unmergeConfirm";modal:true;anchors.centerIn:parent;width:Math.min(480,window.width-40)
        title:"Unmerge"
        contentItem:Label {text:pendingUnmergeNotice;wrapMode:Text.Wrap;textFormat:Text.PlainText}
        footer:DialogButtonBox {
            Button {objectName:"cancelUnmerge";text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:unmergeConfirm.close()}
            Button {objectName:"confirmUnmerge";text:"Unmerge";DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole;onClicked:{unmergeConfirm.close();captureLedgerView("review");workflow.command("unmerge")}}
        }
    }
    Menu {
        id:ledgerContext;objectName:"ledgerContext";popupType:Popup.Item;cascade:true
        delegate:LedgerMenuItem {}
        LedgerMenuItem {
            objectName:"createRuleContext"
            text:ruleLimitReached?"Create rule… (rule limit reached)":"Create rule…"
            enabled:canCreateLedgerRule()
            onTriggered:if(canCreateLedgerRule())transactionRuleAction()
        }
        LedgerMenuItem {
            objectName:"openLedgerCategoryFilter";text:"Change category…"
            enabled:ledgerCategoryMenu.enabled
            onTriggered: {
                const point=ledgerContext.parent.mapToItem(window.contentItem,ledgerContext.x,ledgerContext.y)
                showLedgerCategoryMenu(point)
            }
        }
        LedgerMenuItem {objectName:"addTransactionContext";text:"Add transaction…";enabled:!window.reportLedger && !s.readOnly && !workflow.busy;onTriggered:addTransaction()}
        LedgerMenuItem {objectName:"setMemoSelection";text:"Set memo…";enabled:!s.readOnly && !workflow.busy && (s.selectionCount||0)>0;onTriggered:editSelectedMemos()}
        LedgerMenuItem {objectName:"renamePayeeSelection";text:"Set payee…";enabled:!s.readOnly && !workflow.busy && (s.selectionCount||0)>0;onTriggered:editSelectedTransactions(false)}
        LedgerMenuItem {objectName:"duplicateMergeSelection";text:"Merge";enabled:!window.reportLedger && ledgerMergeEnabled();onTriggered:guard(ledgerMerge)}
        LedgerMenuItem {objectName:"unmergeSelection";text:"Unmerge";enabled:!window.reportLedger && !s.readOnly && !workflow.busy && !!s.canUnmerge;onTriggered:guard(function(){pendingUnmergeNotice=s.unmergeNotice||"";if(pendingUnmergeNotice.length)unmergeConfirm.open();else{captureLedgerView("review");workflow.command("unmerge")}})}
        LedgerMenuItem {objectName:"mergeSelection";text:"Link to other account…";enabled:!window.reportLedger && !s.readOnly && !!s.transfersSupported && !workflow.busy && (s.selectionCount||0)===1;onTriggered:mergeSelected()}
        LedgerMenuItem {objectName:"restoreImportedSelection";text:"Restore imported values…";enabled:!s.readOnly && !workflow.busy && (s.selectionCount||0)>0;onTriggered:editSelectedTransactions(true)}
        LedgerMenuItem {objectName:"deleteSelectedContext";text:"Delete selected…";enabled:!s.readOnly && !workflow.busy && (s.selectionCount||0)>0;onTriggered:removeSelected()}
    }
    Popup {
        id:ledgerCategoryMenu
        objectName:"ledgerCategoryMenu";popupType:Popup.Item
        parent:window.contentItem;modal:true;dim:false;focus:true
        closePolicy:Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed:ledger.forceActiveFocus()
        property real anchorX:10
        property real anchorY:10
        x:Math.max(10,Math.min(anchorX,window.width-width-10))
        y:Math.max(10,Math.min(anchorY,window.height-height-10))
        property alias currentIndex:categoryMatches.currentIndex
        readonly property int count:filteredChoices.length
        function eligible(index) {const c=filteredChoices[index];return !!c && (!c.account || c.accountId!==s.accountId)}
        function acceptChoice() {if(eligible(currentIndex))chooseLedgerCategory(filteredChoices[currentIndex])}
        enabled:!s.readOnly && !!s.transfersSupported && !workflow.busy && (s.selectionCount||0)>0
        width:Math.min(categorySelectorWidth,window.width-40);height:Math.min(420,window.height-20,contentItem.contentHeight+topPadding+bottomPadding)
        readonly property var filteredChoices:ledgerCategoryChoices.filter(c=>c.path.toLowerCase().indexOf(ledgerCategoryFilter.text.toLowerCase())>=0)
        function moveChoice(direction) {
            let index=currentIndex+direction
            while(index>=0 && index<count) {
                if(eligible(index)){currentIndex=index;categoryMatches.positionViewAtIndex(index,ListView.Contain);return}
                index+=direction
            }
        }
        function resetChoice() {currentIndex=-1;moveChoice(1);categoryMatches.positionViewAtBeginning()}
        onOpened: {ledgerContext.close();ledgerCategoryFilter.text="";resetChoice();ledgerCategoryFilter.forceActiveFocus()}
        contentItem:ColumnLayout {
            spacing:4
            readonly property real contentHeight:ledgerCategoryFilter.implicitHeight+spacing+Math.max(categoryChoiceRowHeight,categoryMatches.contentHeight)
            NavigableTextField {
                id:ledgerCategoryFilter;objectName:"ledgerCategoryFilter"
                Layout.fillWidth:true
                placeholderText:"Filter categories…";Accessible.name:"Filter categories"
                selectByMouse:true;maximumLength:256
                onTextChanged:Qt.callLater(ledgerCategoryMenu.resetChoice)
                Keys.priority:Keys.BeforeItem
                Keys.onPressed:function(event) {
                    if(event.key===Qt.Key_Down || event.key===Qt.Key_Up) {
                        ledgerCategoryMenu.moveChoice(event.key===Qt.Key_Down?1:-1);event.accepted=true
                    } else if(event.key===Qt.Key_Return || event.key===Qt.Key_Enter || event.key===Qt.Key_Tab) {
                        ledgerCategoryMenu.acceptChoice()
                        event.accepted=true
                    } else if(event.key===Qt.Key_Escape) {
                        ledgerCategoryMenu.close();ledgerContext.close();ledger.forceActiveFocus();event.accepted=true
                    }
                }
            }
            ListView {
                id:categoryMatches;objectName:"ledgerCategoryMatches"
                Layout.fillWidth:true;Layout.fillHeight:true
                implicitHeight:Math.max(categoryChoiceRowHeight,contentHeight)
                model:ledgerCategoryMenu.filteredChoices;clip:true;spacing:0
                currentIndex:-1;boundsBehavior:Flickable.StopAtBounds
                ScrollBar.vertical:UsableScrollBar {objectName:"ledgerCategoryScrollBar"}
                Label {anchors.centerIn:parent;text:"No matches";visible:ledgerCategoryMenu.filteredChoices.length===0}
                delegate:LedgerMenuItem {
                    id:categoryChoice
                    required property var modelData
                    required property int index
                    objectName:"ledgerCategoryChoice_"+index
                    width:categoryMatches.width-16
                    focusPolicy:Qt.NoFocus
                    highlighted:index===categoryMatches.currentIndex
                    onHoveredChanged:if(hovered)categoryMatches.currentIndex=index
                    text:modelData.path.replace(/&/g,"&&")
                    enabled:!modelData.account || modelData.accountId!==s.accountId
                    padding:0;topPadding:0;bottomPadding:0;leftPadding:8;rightPadding:8;spacing:0
                    icon.width:0;icon.height:0
                    implicitHeight:categoryChoiceRowHeight;height:categoryChoiceRowHeight
                    background:Rectangle {
                        implicitWidth:200;implicitHeight:categoryChoice.height
                        color:categoryChoice.enabled && (categoryChoice.highlighted || categoryChoice.down)?theme.selection:"transparent"
                        border.color:theme.border
                        border.width:categoryChoice.enabled && categoryChoice.highlighted && Qt.styleHints.accessibility.contrastPreference===Qt.HighContrast?1:0
                    }
                    onTriggered:chooseLedgerCategory(modelData)
                }
            }
        }
    }
    function showLedgerCategoryMenu(point) {
        ledgerCategoryMenu.anchorX=point.x
        ledgerCategoryMenu.anchorY=point.y
        ledgerContext.close()
        ledgerCategoryMenu.open()
    }
    function changeCategoryFromLedgerShortcut() {
        guard(function(){
            if(!ledger.visible || !ledgerCategoryMenu.enabled)return
            const anchor=ledger.itemAtIndex(s.selectionIndex??-1) || ledger
            showLedgerCategoryMenu(anchor.mapToItem(window.contentItem,0,0))
        })
    }
    property string ledgerRuleInspection: ""
    property bool ledgerRuleContextReady: false
    readonly property bool canRequestLedgerRule: {
        let generation=ruleEditGeneration
        const rows=s.selection||[]
        return !workflow.busy && !s.readOnly && !!s.rulesSupported && rows.length===1 && !!rows[0].batch
            && canAddRule
    }
    function canCreateLedgerRule() {
        if(!ledgerRuleContextReady || !canRequestLedgerRule || !selected.batch || selected.newManual)return false
        const row=s.selection[0]
        return row.batch===selected.batch && row.ordinal===selected.ordinal && ruleCreateChoices().length>0
    }
    function inspectLedgerRuleSelection(source) {
        ledgerRuleContextReady=false
        const rows=s.selection||[]
        if(!s.rulesSupported || rows.length!==1)return
        ledgerRuleInspection=source
        editorClosed=true
        workflow.command("inspect",{batch:rows[0].batch,ordinal:rows[0].ordinal})
    }
    function createRuleFromLedgerShortcut() {
        guard(function(){if(ledger.visible && canRequestLedgerRule)inspectLedgerRuleSelection("shortcut")})
    }
    function openLedgerContext(row) {
        if(workflow.busy)return
        const target=row>=0?workflow.rowRecord(row):null
        guard(function(){
            if(target && !(s.selectionKeys||{})[target.batch+":"+target.ordinal]) {
                const index=workflow.occurrenceIndex(target.batch,target.ordinal)
                if(index<0)return
                workflow.command("select",{row:index})
            }
            inspectLedgerRuleSelection("menu")
            ledgerContext.popup()
        })
    }
    function restoreViewport(saved) {
        if(!saved || ledger.count===0)return
        ledger.forceLayout()
        let index=workflow.occurrenceIndex(saved.anchor.batch || "",saved.anchor.ordinal===undefined?-1:saved.anchor.ordinal)
        if(index<0)index=Math.max(0,Math.min(saved.index||0,ledger.count-1))
        ledger.positionViewAtIndex(index,ListView.Beginning)
        ledger.forceLayout()
        let item=ledger.itemAtIndex(index)
        if(item)ledger.contentY=Math.max(ledger.originY,Math.min(item.y+(saved.offset||0),ledger.originY+Math.max(0,ledger.contentHeight-ledger.height)))
        if(saved.horizontal!==undefined)ledgerScroll.contentItem.contentX=Math.max(0,Math.min(saved.horizontal,ledgerScroll.contentWidth-ledgerScroll.availableWidth))
    }
    property int accountViewportRestoreSerial: 0
    function restoreAccountViewport() {
        const account=s.accountId, saved=accountViewports[account], serial=++accountViewportRestoreSerial
        if(!saved)return
        Qt.callLater(function(){
            if(serial!==accountViewportRestoreSerial || currentPage!=="ledger" || s.accountId!==account)return
            restoreViewport(saved)
            // Materializing the anchored row can attach the open inline editor,
            // changing its height. Restore once more after that layout settles.
            Qt.callLater(function(){
                if(serial===accountViewportRestoreSerial && currentPage==="ledger" && s.accountId===account)restoreViewport(saved)
            })
        })
    }
    // Viewport restoration is session-only.
    property var ledgerViewRestore: null
    property string ledgerViewKind: ""
    readonly property var ledgerColumnWeights: reportLedger?[0.12,0.20,0.18,0.16,0.12,0.10,0.12]:[0.14, 0.24, 0.17, 0.15, 0.14, 0.16]
    readonly property int ledgerCategoryColumn: reportLedger?3:2
    readonly property int ledgerGutter: 20
    property var accountLedgerWidths: workflow.ledgerColumnWidths(false)
    property var reportLedgerWidths: workflow.ledgerColumnWidths(true)
    property bool ledgerColumnDragging: false
    readonly property bool ledgerColumnsFixed: (reportLedger?reportLedgerWidths:accountLedgerWidths).length===(reportLedger?7:6)
    readonly property real ledgerSheetWidth: {
        const available=ledgerScroll?ledgerScroll.availableWidth:0
        if(!ledgerColumnsFixed) return Math.max(1080, available)
        let sum=0
        for(const width of (reportLedger?reportLedgerWidths:accountLedgerWidths)) sum+=Number(width)
        return Math.max(sum+ledgerGutter, available)
    }
    TextMetrics {id:ledgerColumnMetrics;font:window.font;text:" "}
    function wrappedTip(value) {
        const text=String(value??"")
        const limit=64
        let out="", column=0
        for(let i=0;i<text.length;++i) {
            const ch=text.charAt(i)
            if(ch==="\n" || ch==="\r") {out+="\n";column=0;continue}
            if(column>=limit && (ch===" " || column>=limit+16)) {out+="\n";column=0}
            out+=ch
            column+=1
        }
        return out
    }
    function ledgerHeaderButton() {
        const cell=ledgerHeaders.itemAt(0)
        return cell && cell.headerButton?cell.headerButton:null
    }
    function ledgerMeasure(sample) {
        const button=ledgerHeaderButton()
        if(button) ledgerColumnMetrics.font=button.font
        ledgerColumnMetrics.text=sample
        return Math.ceil(ledgerColumnMetrics.width)
    }
    function ledgerColumnChrome() {
        const button=ledgerHeaderButton()
        if(!button) return 32
        return button.leftPadding+button.rightPadding+Math.max(0, 8-button.rightPadding)+4
    }
    function ledgerColumnTitle(index, report) {
        const names=report?["Date","Payee","Account","Category","Withdrawal","Deposit","In report"]:["Date","Payee","Category","Withdrawal","Deposit","Balance"]
        return names[index]||""
    }
    function ledgerAmountSample() {
        if(s.amountFormatting===false) return "12345.67"
        const style=s.amountStyle||"comma-dot"
        if(style==="dot-comma") return "12.345,67"
        if(style==="space-comma") return "12 345,67"
        return "12,345.67"
    }
    function ledgerDateSample() {
        const example=workflow.dateFormatExample(s.dateFormat||"YYYY-MM-DD")
        if(!example || example.length>16 || example.indexOf("Invalid")===0) return "2026-10-28"
        return example
    }
    function ledgerColumnMinimum(index, report) {
        const which=report===undefined?reportLedger:report
        const sortable=which?index!==6:true
        const money=which?index===4 || index===5:index>=3
        let sample=ledgerColumnTitle(index, which)+(sortable?" ▼":"")
        if(index===0) {const date=ledgerDateSample();if(ledgerMeasure(date)>ledgerMeasure(sample)) sample=date}
        else if(money) {const amount=ledgerAmountSample();if(ledgerMeasure(amount)>ledgerMeasure(sample)) sample=amount}
        return ledgerMeasure(sample)+ledgerColumnChrome()
    }
    function ledgerColumnWidth(index) {
        if(ledgerColumnsFixed) return Number((reportLedger?reportLedgerWidths:accountLedgerWidths)[index])
        return Math.max(0, ledgerSheetWidth-ledgerGutter)*ledgerColumnWeights[index]
    }
    function beginLedgerColumnResize() {
        ledgerColumnDragging=true
        if(ledgerColumnsFixed) return
        const count=reportLedger?7:6
        const next=[]
        for(let i=0;i<count;++i) next.push(Math.max(ledgerColumnMinimum(i), Math.round(ledgerColumnWidth(i))))
        if(reportLedger) reportLedgerWidths=next
        else accountLedgerWidths=next
    }
    function setLedgerColumnWidth(index, width) {
        const count=reportLedger?7:6
        const current=(reportLedger?reportLedgerWidths:accountLedgerWidths).slice()
        if(current.length!==count) return
        const next=Math.round(Math.max(ledgerColumnMinimum(index), Math.min(4000, width)))
        if(Number(current[index])===next) return
        current[index]=next
        if(reportLedger) reportLedgerWidths=current
        else accountLedgerWidths=current
    }
    function finishLedgerColumnResize() {
        ledgerColumnDragging=false
        const widths=reportLedger?reportLedgerWidths:accountLedgerWidths
        if(widths.length===(reportLedger?7:6)) workflow.saveLedgerColumnWidths(reportLedger, widths)
    }
    function ledgerColumnText(record, index) {
        if(!record) return ""
        if(index===ledgerCategoryColumn && (record.splits||[]).length>1)
            return (!!splitViews[splitKey(record)]?"▾ ":"▸ ")+record.splits.length+" splits"
        if(reportLedger) {
            if(index===0) return record.date||""
            if(index===1) return record.payee||""
            if(index===2) return record.reportAccount||""
            if(index===3) return record.category||""
            if(index===4) return record.withdrawal||""
            if(index===5) return record.deposit||""
            if(index===6) return record.reportMatches?(record.reportIncluded||""):"No longer included"
            return ""
        }
        if(index===0) return record.date||""
        if(index===1) return record.payee||""
        if(index===2) return record.category||""
        if(index===3) return record.withdrawal||""
        if(index===4) return record.deposit||""
        if(index===5) return record.balance||""
        return ""
    }
    function ledgerColumnTextInset(index, splits) {
        // Category keeps room for the transfer arrow. A split count is a button.
        // Date is inset. A few pixels keep the last glyph off the edge.
        if(index===ledgerCategoryColumn && splits) return 32+8+4
        if(index===ledgerCategoryColumn) return 32+4
        if(index===0) return 8+4
        return 4
    }
    function ledgerColumnContentWidth(index) {
        let widest=0
        const rows=ledger.count
        for(let row=0;row<rows;++row) {
            const record=workflow.rowRecord(row)
            const splits=index===ledgerCategoryColumn && !!record && (record.splits||[]).length>1
            const text=String(ledgerColumnText(record, index)||"")
            const width=text.length?ledgerMeasure(text)+ledgerColumnTextInset(index, splits):0
            if(width>widest) widest=width
        }
        return widest
    }
    function fitLedgerColumn(index) {
        beginLedgerColumnResize()
        setLedgerColumnWidth(index, Math.max(ledgerColumnMinimum(index), ledgerColumnContentWidth(index)))
        finishLedgerColumnResize()
    }
    function clampLedgerColumnSet(report) {
        const count=report?7:6
        const source=report?reportLedgerWidths:accountLedgerWidths
        if(source.length!==count) return
        const next=source.slice()
        let changed=false
        for(let i=0;i<count;++i) {
            const minimum=ledgerColumnMinimum(i, report)
            if(Number(next[i])<minimum) {next[i]=minimum;changed=true}
        }
        if(!changed) return
        if(report) reportLedgerWidths=next
        else accountLedgerWidths=next
        workflow.saveLedgerColumnWidths(report, next)
    }
    function clampLedgerColumns() {
        if(ledgerColumnDragging || !ledgerHeaders.itemAt(0)) return
        clampLedgerColumnSet(false)
        clampLedgerColumnSet(true)
    }
    function sidebarBalanceText(account) {
        return "Balance "+(account.currency||"")+" "+(account.balance||"").replace(/ /g,"\u00a0")
    }
    function unacceptedCount(account) {
        const count=account && account.unaccepted || 0
        return count>0?count:0
    }
    function unacceptedPhrase(account) {
        const count=unacceptedCount(account)
        if(count===0) return ""
        return count+(count===1?" transaction not yet accepted":" transactions not yet accepted")
    }
    function accountAccessibleName(account, archived) {
        const phrase=unacceptedPhrase(account)
        return (archived?"Open archived account ":"Open account ")+account.name+(phrase.length?", "+phrase:"")
    }
    // Hover uses the stronger new-transaction yellow. The paler stripe is too close to white in the light theme.
    function accountNameColor(button, account) {
        if(button.highlighted) return theme.selection
        const waiting=unacceptedCount(account)>0
        if(button.hovered) return waiting?theme.changed:theme.alternate
        return waiting?theme.draft:theme.button
    }
    function captureLedgerView(kind) {
        if(ledger.count===0) {ledgerViewRestore=null;ledgerViewKind="";return}
        let first=ledger.indexAt(1,ledger.contentY+1)
        if(first<0) first=0
        let item=ledger.itemAtIndex(first)
        ledgerViewRestore={anchor:workflow.rowIdentity(first),index:first,offset:item?ledger.contentY-item.y:0,horizontal:ledgerScroll.contentItem.contentX}
        ledgerViewKind=kind
    }
    function guardedPreview(action, args) {
        guard(function(){
            captureLedgerView(action==="preview_bulk"?"bulk":action==="rules_reapply_preview"?"reapply":"change")
            workflow.command(action,args||{})
        })
    }
    function settleLedgerView(action, success) {
        if(ledgerViewRestore===null) return
        let related=false
        let restore=false
        let clear=false
        if(ledgerViewKind==="review") {
            related=action==="review_answer" || action==="review_undo";restore=related;clear=true
        } else if(ledgerViewKind==="selected-edit") {
            related=action==="delete_selection" || action==="rename_payee_selection" || action==="set_memo_selection" || action==="restore_imported_selection" || (action==="undo_edit" || action==="undo_action")
            restore=related;clear=true
        } else if(ledgerViewKind==="category") {
            related=action==="assign_transfer_batch" || action==="release_transfer_batch" || action==="undo_transfer_assignment"
            restore=related;clear=true
        } else if(ledgerViewKind==="bulk") {
            related=action==="preview_bulk" || action==="apply_bulk" || action==="cancel_bulk"
            restore=success && related
            clear=!success || action==="apply_bulk" || action==="cancel_bulk" || !related
        } else if(ledgerViewKind==="reapply") {
            related=action==="rules_reapply_preview" || action==="rules_reapply_apply" || action==="cancel_reapply"
            restore=success && related
            clear=!success || action==="rules_reapply_apply" || action==="cancel_reapply" || !related
        } else if(ledgerViewKind==="change") {
            related=action==="preview_change" || action==="apply_change" || action==="cancel_change"
            restore=success && action==="apply_change"
            clear=!success || action==="apply_change" || action==="cancel_change" || !related
        } else clear=true
        if(!related && !restore) {ledgerViewRestore=null;ledgerViewKind="";return}
        if(restore) {
            let saved=ledgerViewRestore
            const revealReview=ledgerViewKind==="review" && action==="review_answer" && success
            if(clear) {ledgerViewRestore=null;ledgerViewKind=""}
            Qt.callLater(function(){restoreViewport(saved);Qt.callLater(function(){restoreViewport(saved);if(revealReview && s.selectionIndex>=0)ledger.positionViewAtIndex(s.selectionIndex,ListView.Contain)})})
            return
        }
        if(clear) {ledgerViewRestore=null;ledgerViewKind=""}
    }
    // Navigation is local to this document; pages stay alive to retain ledger view state.
    readonly property bool reportLedger: currentPage==="reports" && reportsWorkspace.mode==="detail"
    readonly property string ledgerStatementAccount: currentPage==="ledger" && !reportLedger ? (s.accountId||"") : ""
    property var pendingReportNavigation:null
    property var pendingReportRestore: null
    property string currentPage: "ledger"
    property string historyOpenId: ""
    property string historySelectedKey: ""
    property string historyAccountSeen: ""
    property var navigation: [{page:"ledger",account:""}]
    property int navigationIndex: 0
    property var pendingAccountNavigation: null
    property bool addingAccount: false
    property string accountCreationId: ""
    property string accountCreationDate: ""
    property bool sidebarVisible: true
    function revealAccountEntry() {
        const scroll=accountScroll.contentItem
        if(!scroll)return
        const minimum=scroll.originY
        const maximum=minimum+Math.max(0,scroll.contentHeight-scroll.height)
        let position=scroll.contentY
        if(addingAccount) {
            const top=newAccountName.mapToItem(scroll.contentItem,0,0).y
            if(top<position)position=top
            else if(top+newAccountName.height>position+scroll.height)
                position=top+newAccountName.height-scroll.height
        }
        scroll.contentY=Math.max(minimum,Math.min(maximum,position))
    }
    Connections {
        target:accountScroll.contentItem
        function onContentHeightChanged(){Qt.callLater(window.revealAccountEntry)}
        function onHeightChanged(){Qt.callLater(window.revealAccountEntry)}
    }
    // Drag state stays outside delegates so a completed reorder can replace them safely.
    property var accountDragRow: null
    property point accountDragPointer: Qt.point(0,0)
    property point accountDragOffset: Qt.point(0,0)
    property int accountDropIndex: -1
    property point accountDropPoint: Qt.point(0,0)
    function cancelAccountDrag() {accountDragRow=null;accountDropIndex=-1}
    function moveAccountDrag(point) {
        accountDragPointer=point
        accountDropIndex=-1
        if(!accountDragRow)return
        const viewport=accountScroll.mapFromItem(window.contentItem,point.x,point.y)
        if(viewport.x<0 || viewport.x>=accountScroll.availableWidth || viewport.y<0 || viewport.y>accountScroll.height)return
        const local=accountRows.mapFromItem(window.contentItem,point.x,point.y)
        const last=accountRepeater.itemAt(accountRepeater.count-1)
        if(!last || local.y<0 || local.y>last.y+last.height+6)return
        for(let i=0;i<accountRepeater.count;++i){
            const row=accountRepeater.itemAt(i)
            if(local.y<row.y+row.height/2){accountDropIndex=i;accountDropPoint=accountRows.mapToItem(window.contentItem,0,row.y);return}
        }
        accountDropIndex=accountRepeater.count;accountDropPoint=accountRows.mapToItem(window.contentItem,0,last.y+last.height)
    }
    function finishAccountDrag() {
        if(!accountDragRow)return
        const id=accountDragRow.modelData.id
        const slot=accountDropIndex
        cancelAccountDrag()
        if(slot<0)return
        let ids=(s.sidebarAccounts||s.accounts||[]).map(row=>row.id)
        const from=ids.indexOf(id)
        const to=slot>from?slot-1:slot
        if(from<0 || from===to)return
        ids.splice(from,1);ids.splice(to,0,id)
        workflow.reorderAccounts(ids)
    }
    Shortcut {sequence:"Escape";enabled:accountDragRow!==null;onActivated:cancelAccountDrag()}
    onActiveChanged: {
        if(!active)cancelAccountDrag()
        // A transient parent can remain "active" while Help has input. Wait
        // for focus to settle and check both Help reading surfaces as well.
        Qt.callLater(function(){
            if(window.active && !helpMenuTracking && !(helpWindowInstance && helpWindowInstance.readingActive))
                helpFocusTransfer=false
        })
    }
    Timer {
        interval:30;repeat:true;running:accountDragRow!==null
        onTriggered:{
            const point=accountScroll.mapFromItem(window.contentItem,accountDragPointer.x,accountDragPointer.y)
            if(point.x<0 || point.x>=accountScroll.availableWidth || point.y<0 || point.y>accountScroll.height)return
            const scroll=accountScroll.contentItem
            const delta=point.y<28?-10:point.y>accountScroll.height-28?10:0
            if(delta && scroll && scroll.contentHeight>scroll.height){
                scroll.contentY=Math.max(0,Math.min(scroll.contentHeight-scroll.height,scroll.contentY+delta))
                moveAccountDrag(accountDragPointer)
            }
        }
    }
    Rectangle {
        objectName:"accountDragPreview";parent:window.contentItem;z:1000
        visible:accountDragRow!==null;color:window.palette.window;border.color:theme.border;radius:3
        x:accountDragPointer.x-accountDragOffset.x+12;y:accountDragPointer.y-accountDragOffset.y
        width:accountDragRow?accountDragRow.width:0;height:accountDragRow?accountDragRow.height:0
        opacity:0.9
        ShaderEffectSource {anchors.fill:parent;sourceItem:accountDragRow;live:true}
    }
    function resetNavigation() {
        ++accountViewportRestoreSerial;accountViewports={};pendingCounterpart=null;pendingMissingDestination=null;pendingMerge=null;mergeHint="";pendingReviewLedger=null;suppressReviewSelectionClear=false;reviewReturnPending=false;currentPage="ledger"
        navigation=[{page:"ledger",account:s.accountId||""}];navigationIndex=0
        pendingAccountNavigation=null;pendingReportNavigation=null;pendingReportRestore=null
    }
    function pushNavigation(page, reportId, drill) {
        navigation=navigation.slice(0,navigationIndex+1).concat([{page:page,account:s.accountId,reportId:reportId,drill:drill}])
        navigationIndex=navigation.length-1
        if(page==="reports" && !reportId)reportsWorkspace.mode="workspace"
        currentPage=page
    }
    function navigate(page) {
        if(workflow.busy || !s.active || page===currentPage) return
        guard(function(){
            if(s.reportLedgerActive){pendingReportNavigation=function(){navigate(page)};workflow.command("report_leave");return}
            rememberAccountViewport()
            pushNavigation(page)
            if(page==="ledger")restoreAccountViewport()
            if(page==="rules"){ruleApplyAllAccounts=true;rulePreviewKey=""}
        })
    }
    function chooseAccount(id) {
        if(workflow.busy) return
        if(id===s.accountId) {navigate("ledger");return}
        guard(function(){rememberAccountViewport();workflow.command("select_account",{id:id})})
    }
    function editOpening() {
        if(workflow.busy || s.readOnly || !s.accountSelected)return
        guard(function(){correctDate.text=s.openingDate||"";correctAmount.text=s.opening||"";correctOpeningDialog.open()})
    }
    function acceptDialog(dialog) {
        const ok=dialog.standardButton(Dialog.Ok)
        if(dialog.opened && !workflow.busy && ok && ok.enabled) dialog.accept()
    }
    property var pendingAccountMenu: null
    function openAccountMenu(id, item, x, y) {
        if(workflow.busy) return
        const point=item.mapToItem(window.contentItem,x,y)
        guard(function(){
            if(id===s.accountId) { accountContext.popup(point.x,point.y); return }
            pendingAccountMenu={id:id,x:point.x,y:point.y}
            rememberAccountViewport()
            workflow.command("select_account",{id:id})
        })
    }
    Menu {
        id:accountContext;objectName:"accountContextMenu"
        LedgerMenuItem {objectName:"accountImport";text:"Import…";enabled:!s.readOnly && !workflow.busy;onTriggered:{importTarget=s.accountId;importDialog.open()}}
        LedgerMenuItem {objectName:"discardImport";text:"Discard new transactions…";enabled:!s.readOnly && !workflow.busy;onTriggered:guard(function(){discardDialog.open()})}
        parent:window.contentItem
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"renameAccount";text:"Rename…";visible:!!s.accountSelected;enabled:!workflow.busy;onTriggered:guard(function(){renameField.text=s.name||"";renameDialog.open()})}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"archiveAccount";text:"Archive";visible:!!s.accountSelected && !s.archived;enabled:!workflow.busy;onTriggered:guard(function(){workflow.command("archive_account",{operation:workflow.newIdentity()})})}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"reactivateAccount";text:"Reactivate";visible:!!s.archived;enabled:!workflow.busy;onTriggered:guard(function(){workflow.command("reactivate_account",{operation:workflow.newIdentity()})})}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"deleteAccount";text:"Delete…";visible:!!s.accountSelected;enabled:!workflow.busy;onTriggered:guard(function(){workflow.command("preview_account_deletion")})}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"correctOpening";text:"Correct opening…";visible:!!s.accountSelected && !s.readOnly;enabled:!workflow.busy;onTriggered:editOpening()}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"reassignCurrency";text:"Reassign currency…";visible:!!s.accountSelected && !s.readOnly;enabled:!workflow.busy;onTriggered:guard(function(){currencySearch.text="";currencyDialog.open()})}
        LedgerMenuItem {height:visible?implicitHeight:0;objectName:"undoAccountCommand";text:"Undo opening or currency…";visible:!!s.undoableAccountOperation;enabled:!workflow.busy;onTriggered:undoEdit()}
    }
    function historyAccountsText(action) {
        const names=action && action.accountList || []
        return names.join(", ")
    }
    function selectedHistoryMember(action) {
        if(!action)return null
        const key=historySelectedKey
        const mark=key.lastIndexOf(":")
        if(mark<0 || key.slice(0,mark)!==(action.id||""))return null
        const row=(action.members||[])[Number(key.slice(mark+1))]
        return row && row.inLedger?row:null
    }
    function chooseHistoryMember(action) {
        if(!action){historySelectedKey="";return}
        const members=action.members||[]
        if(action.id===(s.historyFocus||"") && (s.historyFocusBatch||"")!==""){
            for(let i=0;i<members.length;++i){
                const row=members[i]
                if(row.batch===s.historyFocusBatch && Number(row.ordinal)===Number(s.historyFocusOrdinal)){
                    historySelectedKey=row.inLedger?action.id+":"+i:""
                    return
                }
            }
        }
        for(let i=0;i<members.length;++i) if(members[i].inLedger){historySelectedKey=action.id+":"+i;return}
        historySelectedKey=""
    }
    function syncHistoryOpen() {
        const account=s.accountId||""
        const accountChanged=account!==historyAccountSeen
        if(accountChanged){historyOpenId="";historySelectedKey="";historyAccountSeen=account}
        const focus=s.historyFocus||""
        const rows=s.history||[]
        const keep=function(row){
            historyOpenId=row.id
            if(!selectedHistoryMember(row))chooseHistoryMember(row)
        }
        if(focus){
            for(let i=0;i<rows.length;++i) if(rows[i].id===focus){keep(rows[i]);return}
            return
        }
        if(!historyOpenId){historySelectedKey="";return}
        for(let i=0;i<rows.length;++i) if(rows[i].id===historyOpenId){keep(rows[i]);return}
        historyOpenId="";historySelectedKey=""
    }
    function revealHistoryOperation(operation) {
        historyOpenId=String(operation||"")
        const rows=s.history||[]
        for(let i=0;i<rows.length;++i) if(rows[i].id===historyOpenId){chooseHistoryMember(rows[i]);return}
        historySelectedKey=""
    }
    function traverseNavigation(delta) { traverseNavigationTo(delta,false) }
    function traverseNavigationTo(delta, focusLedger) {
        const destination=navigationIndex+delta
        if(workflow.busy || !s.active || destination<0 || destination>=navigation.length) return
        guard(function(){restoreNavigation(destination, focusLedger)})
    }
    function showNavigationDestination(index, page, focusLedger) {
        navigationIndex=index;currentPage=page
        if(focusLedger)Qt.callLater(function(){
            if(navigationIndex===index && currentPage===page && ledger.visible)
                ledger.forceActiveFocus()
        })
    }
    function restoreNavigation(index, focusLedger) {
        const destination=navigation[index]
        // Return from a rule to the still-open drill-down, including rows changed by the rule.
        if(s.reportLedgerActive && currentPage==="rules" && destination.drill) {
            showNavigationDestination(index,"reports",focusLedger);return
        }
        if(s.reportLedgerActive) {
            pendingReportNavigation=function(){restoreNavigation(index,focusLedger)}
            workflow.command("report_leave");return
        }
        rememberAccountViewport()
        if(destination.page==="reports") {
            if(destination.drill || (destination.reportId && destination.reportId!==(s.reportResult||{}).id)) {
                pendingReportRestore={index:index,focusLedger:focusLedger}
                const args={id:destination.reportId,history:true}
                if(destination.drill)args.drill=destination.drill
                workflow.command("report_show",args);return
            }
            reportsWorkspace.mode=destination.reportId?"result":"workspace"
        } else if(destination.account!==s.accountId) {
            pendingAccountNavigation={index:index,page:destination.page,focusLedger:focusLedger}
            workflow.command("select_account",{id:destination.account});return
        }
        showNavigationDestination(index,destination.page,focusLedger)
        if(currentPage==="ledger")restoreAccountViewport()
    }
    Shortcut {sequence:"Ctrl+Shift+B";enabled:!!s.active;onActivated:sidebarVisible=!sidebarVisible}
    Shortcut {objectName:"duplicateMergeShortcut";sequence:"Alt+M";enabled:!window.reportLedger && !!s.active && !workflow.busy && !s.readOnly && ledgerMergeEnabled();onActivated:guard(ledgerMerge)}
    Shortcut {objectName:"mergeShortcut";sequence:"Alt+L";enabled:!window.reportLedger && !!s.active && !workflow.busy && !s.readOnly && !!s.transfersSupported;onActivated:mergeSelected()}
    readonly property bool ledgerKeyboardFocused: ledger.visible && (window.activeFocusItem===ledger ||
        (window.activeFocusItem && window.activeFocusItem.ledgerSelectionRow===true))
    Shortcut {
        sequence:"Alt+R";autoRepeat:false
        enabled:ledgerKeyboardFocused && !ledgerContext.visible && !ledgerCategoryMenu.visible && canRequestLedgerRule
        onActivated:createRuleFromLedgerShortcut()
    }
    Shortcut {
        sequence:"Alt+C";autoRepeat:false
        enabled:ledgerKeyboardFocused && !ledgerContext.visible && !ledgerCategoryMenu.visible && ledgerCategoryMenu.enabled
        onActivated:changeCategoryFromLedgerShortcut()
    }
    Shortcut {sequences:[StandardKey.Back];enabled:!!s.active && !workflow.busy;onActivated:traverseNavigation(-1)}
    Shortcut {sequences:[StandardKey.Forward];enabled:!!s.active && !workflow.busy;onActivated:traverseNavigation(1)}
    property bool restoringImportedText: false
    property bool payeeTouched: false
    property bool memoTouched: false
    property bool categoryDirty: false
    property bool rulesDirty: false
    property bool rulePreviewSingle: false
    property string rulePreviewKey: ""
    property string rulePendingPreviewKey: ""
    property bool currentRulePreview: !!rulePreviewKey && rulePreviewKey===rulesPreviewKey()
    property bool ruleApplyAfterPreview: false
    property string ledgerRuleDraftId: ""
    property bool returnAfterRuleApply: false
    function rulesPreviewKey() {return JSON.stringify([ruleApplyAllAccounts?"*":s.accountId,rulesImage(),rulePreviewSingle?ruleIndex:-1,ruleTransactionScope.currentIndex,false])}
    property int ruleEditGeneration: 0
    property var ruleBaseline: []
    property var ruleBaselineById: Object.create(null)
    readonly property int ruleLimit: s.ruleLimit||0
    readonly property bool ruleLimitReached: ruleLimit>0 && ruleBaseline.length>=ruleLimit
    readonly property bool canAddRule: {
        let generation=ruleEditGeneration
        return !ruleSync && ruleModel.count<ruleLimit && newRuleIndex()<0
    }
    property var ruleMovedIds: ({})
    property string ruleSavingId: ""
    property bool ruleSavingAll: false
    property bool rulesLeaving: false
    function openAbout() {
        helpFocusTransfer = true
        aboutWindow.present(helpMenuReturnItem || window.activeFocusItem)
    }
    AboutWindow {
        id: aboutWindow
        information: workflow.aboutInformation
        mainWindow: window
        onDismissed: {
            const item = returnItem
            Qt.callLater(function() {
                window.requestActivate()
                if (item) item.forceActiveFocus()
                helpFocusTransfer = false
            })
        }
    }
    property var helpWindowInstance: null
    property var helpReturnItem: null
    property var helpMenuReturnItem: null
    property bool helpMenuTracking: false
    property string helpLoadError: ""
    property bool helpOpening: false
    // Native window deactivation can emit editingFinished. Reading Help must
    // not normalize an amount, restore category text, or save a category draft.
    property bool helpFocusTransfer: false
    readonly property bool helpFocusSuspended: helpFocusTransfer || helpMenuTracking || helpMenu.visible || aboutWindow.visible
    property var ruleValidationQueue: []
    property bool ruleValidatingAll: false
    property int unsavedRuleCount: {let generation=ruleEditGeneration;return dirtyRuleIndices().length}
    function ruleImage(r) {return {id:r.id,label:r.label||"",enabled:!!r.ruleOn,scope:r.scope||"transaction",input:r.input||"payee",expression:r.expression||"",payeeTemplate:r.payeeTemplate||"",memoTemplate:r.memoTemplate||"",categoryId:r.categoryId||"",inheritParent:!!r.inheritParent}}
    function setRuleBaseline(rows) {
        const byId=Object.create(null)
        for(const row of rows)byId[row.id]=row
        ruleBaseline=rows
        ruleBaselineById=byId
    }
    function savedRule(id) {return ruleBaselineById[id]}
    function newRuleIndex() {for(let i=0;i<ruleModel.count;i++)if(!savedRule(ruleModel.get(i).id))return i;return -1}
    function ruleChanged(index) {
        if(index<0 || index>=ruleModel.count)return false
        let row=ruleModel.get(index), before=savedRule(row.id)
        if(!before || row.pendingDelete || JSON.stringify(ruleImage(row))!==JSON.stringify(before))return true
        if(!ruleMovedIds[row.id])return false
        let current=[]
        for(let i=0;i<ruleModel.count;i++)if(savedRule(ruleModel.get(i).id))current.push(ruleModel.get(i).id)
        return current.indexOf(row.id)!==ruleBaseline.findIndex(r=>r.id===row.id)
    }
    function dirtyRuleIndices() {let out=[];for(let i=0;i<ruleModel.count;i++)if(ruleChanged(i))out.push(i);return out}
    function updateRulesDirty() {ruleEditGeneration++;rulesDirty=dirtyRuleIndices().length>0;rulePreviewKey=""}
    // The editor and a newly appended delegate change the scroll extent during
    // layout. Restore after polish, then once more after the new extent settles.
    property int ruleRevealPasses: 0
    Timer {
        id:ruleRevealTimer;interval:16
        onTriggered:{
            if(currentPage!=="rules" || ruleIndex<0)return
            const flick=rulesPage.contentItem
            let top=ruleEditor.mapToItem(flick.contentItem,0,0).y-60
            if(ruleIndex===ruleModel.count-1) {
                const row=ruleRepeater.itemAt(ruleIndex)
                if(row)top=Math.min(top,row.mapToItem(flick.contentItem,0,0).y)
            }
            const focused=window.activeFocusItem
            if(focused===ruleCategoryField || focused===ruleApplyButton) {
                const bottom=focused.mapToItem(flick.contentItem,0,focused.height).y
                top=Math.max(top,bottom-rulesPage.availableHeight+12)
            }
            flick.contentY=Math.max(0,Math.min(top,flick.contentHeight-rulesPage.availableHeight))
            if(--ruleRevealPasses>0)restart()
        }
    }
    function revealRuleEditor() {ruleRevealPasses=2;ruleRevealTimer.restart()}
    function helpCatalogObject() {
        try { return helpCatalog } catch (error) { return null }
    }
    function helpOwner() {
        if (rulesLeaving) return rulesLeaveDialog
        if (reportsWorkspace.leaving) return reportsWorkspace.leaveWindow
        return null
    }
    // Release Help before the dialog hides. A transient child of a closing
    // dialog can close with it. The dialog stays application-modal.
    function setRulesLeaving(value) {
        if (!value && rulesLeaving && helpWindowInstance && helpWindowInstance.modalOwner === rulesLeaveDialog)
            helpWindowInstance.modalOwner = null
        rulesLeaving = value
        if (value && helpWindowInstance) helpWindowInstance.modalOwner = rulesLeaveDialog
    }
    function restoreHelpFocus() {
        const owner = helpOwner() || window
        const item = helpReturnItem
        Qt.callLater(function() {
            if (owner && owner.requestActivate) owner.requestActivate()
            if (item && item.forceActiveFocus) item.forceActiveFocus()
            helpFocusTransfer = false
        })
    }
    function presentHelp() {
        helpFocusTransfer = true
        const owner = helpOwner() || window
        if (!helpWindowInstance.visible || owner.active)
            helpReturnItem = helpMenuReturnItem || owner.activeFocusItem
        helpWindowInstance.modalOwner = helpOwner()
        helpWindowInstance.syncOwner()
        helpWindowInstance.show()
        helpWindowInstance.raise()
        helpWindowInstance.requestActivate()
    }
    function screenHelpTarget() {
        if (rulesLeaving) return "help:use-rules#keep-and-change-your-rules"
        if (reportsWorkspace.leaving) return "help:answer-with-reports#keep-and-change-your-reports"
        // Qt Quick dialogs share the main window. Read the visible dialog,
        // never its text, selected values, or an error payload.
        const dialogs = [bulkCategoryDialog, selectedEditDialog, deleteSelectionDialog, overwriteDialog, importCategories, importMapping, importDateOrder, importDestinationDialog, splitMismatch, unsaved, changePreview, mergePreview, bulkDialog, reapplyDialog, transferSuggestionSettings, ruleSplitDialog, matchedRuleDialog, categoryPicker, renameDialog, deleteAccountDialog, deleteCategoryDialog, correctOpeningDialog, currencyDialog, acceptanceDialog, mappedTransferConfirm, importUndoPicker, importUndoConfirm, discardDialog, closeAuditFailure, quitCommit, linkExclusionDialog, statusExplanationDialog, statusDetails, reviewSurvivor, reviewDifference]
        for (const dialog of dialogs) if (dialog.visible) return dialog.helpTarget
        if (!s.active) return "help:create-open-file"
        if (addingAccount) return "help:set-up-accounts#add-an-account"
        if (search.activeFocus) return "help:search-examples"
        if (currentPage === "review") return "help:review-duplicates-transfers"
        if (currentPage === "categories") return "help:organize-categories"
        if (currentPage === "rules") return "help:use-rules"
        if (currentPage === "reports") return reportLedger ? "help:answer-with-reports#open-the-transactions-behind-an-amount" : "help:answer-with-reports"
        if (currentPage === "history") return "help:add-correct-transactions#undo-a-saved-change"
        if (currentPage === "settings") return "help:look-after-your-work"
        if (editEnabled) return "help:add-correct-transactions"
        return "help:find-transactions"
    }
    function openContextHelp(target) {
        openHelp()
        if (helpWindowInstance) helpWindowInstance.followLink(target)
    }
    function openHelp() {
        const catalog = helpCatalogObject()
        if (!catalog || !catalog.loaded) { helpLoadError = "Help could not be opened."; return }
        helpLoadError = ""
        if (helpWindowInstance) { presentHelp(); return }
        if (helpOpening) return
        helpOpening = true
        const component = Qt.createComponent("qrc:/ispentit/HelpWindow.qml")
        if (component.status !== Component.Ready) {
            helpOpening = false
            helpLoadError = "Help could not be opened."
            console.warn(component.errorString())
            return
        }
        helpWindowInstance = component.createObject(null, {catalog: catalog, mainWindow: window})
        helpOpening = false
        if (!helpWindowInstance) {
            helpLoadError = "Help could not be opened."
            console.warn(component.errorString())
            return
        }
        helpWindowInstance.helpClosed.connect(restoreHelpFocus)
        presentHelp()
    }
    function showRulesLeave() {
        showRulesPage()
        rulesLeaveDialog.x=window.x+(window.width-rulesLeaveDialog.width)/2
        rulesLeaveDialog.y=window.y+(window.height-rulesLeaveDialog.height)/2
        setRulesLeaving(true)
        rulesLeaveDialog.requestActivate()
    }
    function stayInRules() {setRulesLeaving(false);pendingAction=null}
    Connections {
        target: reportsWorkspace
        function onLeaveShown() { if (helpWindowInstance) helpWindowInstance.modalOwner = reportsWorkspace.leaveWindow }
        function onLeaveHiding() { if (helpWindowInstance && helpWindowInstance.modalOwner === reportsWorkspace.leaveWindow) helpWindowInstance.modalOwner = null }
        function onHelpRequested(target) { openContextHelp(target) }
    }
    Window {
        id:rulesLeaveDialog;objectName:"rulesLeaveDialog"
        transientParent:window
        flags:Qt.Dialog | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowCloseButtonHint
        // WindowModal becomes an attached sheet on macOS, without a draggable title bar.
        modality:Qt.ApplicationModal
        title:"Save changes before leaving Rules?"
        width:620;height:rulesLeaveContent.implicitHeight+40
        minimumWidth:620;maximumWidth:620
        minimumHeight:rulesLeaveContent.implicitHeight+40
        maximumHeight:rulesLeaveContent.implicitHeight+40
        color:window.palette.window
        visible:rulesLeaving
        onClosing:function(close) {
            // Quit also closes hidden windows with native handles. Only an active
            // confirmation may veto closure; a dismissed dialog must allow exit.
            if(!rulesLeaving || allowClose)return
            close.accepted=false
            if(!workflow.busy && !ruleValidatingAll)stayInRules()
        }
        Shortcut {sequence:"Escape";enabled:rulesLeaving && !workflow.busy && !ruleValidatingAll;onActivated:stayInRules()}
        Shortcut {sequences:[StandardKey.HelpContents];context:Qt.WindowShortcut;enabled:rulesLeaving;onActivated:openContextHelp("help:use-rules#keep-and-change-your-rules")}
        ColumnLayout {
            id:rulesLeaveContent;objectName:"rulesLeaveContent"
            anchors.top:parent.top;anchors.left:parent.left;anchors.right:parent.right
            anchors.margins:20;spacing:16
            UsableScrollView {
                Layout.fillWidth:true;Layout.preferredHeight:Math.min(240,rulesLeaveNames.implicitHeight);contentWidth:availableWidth
                Label {
                id:rulesLeaveNames;width:parent.width;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:{let generation=ruleEditGeneration;return dirtyRuleIndices().map(i=>{let r=ruleModel.get(i);return (r.label||"Unnamed rule")+" · "+(r.pendingDelete?"Remove":!savedRule(r.id)?"New":"Edited")}).join("\n")}
                }
            }
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {objectName:"rulesGuardHelp";text:"Help";focusPolicy:Qt.TabFocus;onClicked:openContextHelp("help:use-rules#keep-and-change-your-rules")}
                Button {objectName:"rulesGuardSave";enabled:!workflow.busy && !ruleValidatingAll;text:"Save all changes";onClicked:saveAllRulesAndLeave()}
                Button {objectName:"rulesGuardDiscard";enabled:!workflow.busy && !ruleValidatingAll;text:"Discard all changes";onClicked:workflow.command("rules_discard")}
                Button {objectName:"rulesGuardStay";enabled:!workflow.busy && !ruleValidatingAll;text:"Cancel";onClicked:stayInRules()}
            }
        }
    }
    function discardRule() {
        if(ruleIndex<0)return
        let row=ruleModel.get(ruleIndex),before=savedRule(row.id),index=ruleIndex
        if(!before && row.id===ledgerRuleDraftId) ledgerRuleDraftId=""
        if(before && !ruleMovedIds[row.id])ruleModel.set(index,ruleRow(before))
        else if(before) {
            ruleModel.remove(index)
            let after=ruleBaseline.slice(ruleBaseline.findIndex(r=>r.id===before.id)+1).map(r=>r.id)
            index=ruleModel.count
            for(let i=0;i<ruleModel.count;i++)if(after.indexOf(ruleModel.get(i).id)>=0 || !savedRule(ruleModel.get(i).id)){index=i;break}
            ruleModel.insert(index,ruleRow(before))
        }
        else {ruleModel.remove(index);index=Math.min(index,ruleModel.count-1)}
        openRule(index);updateRulesDirty()
    }
    function saveAllRulesAndLeave() {
        if(!acceptRuleCategory()){stayInRules();revealRuleEditor();return}
        ruleValidationQueue=dirtyRuleIndices().filter(i=>!ruleModel.get(i).pendingDelete).map(i=>ruleModel.get(i).id)
        ruleValidatingAll=true;validateNextRule()
    }
    function validateNextRule() {
        if(!ruleValidationQueue.length) {
            ruleValidatingAll=false;ruleSavingAll=true;ruleSavingId=""
            workflow.command("rules_save",{rules:rulesImage()});return
        }
        let id=ruleValidationQueue.shift()
        for(let i=0;i<ruleModel.count;i++)if(ruleModel.get(i).id===id){openRule(i);break}
        previewThisRule()
    }
    property int ruleIndex: -1
    property string ruleCategoryId: ""
    property bool guardHandoff: false
    property bool ruleSync: false
    property string categoryAction: ""
    property string categoryFormId: ""
    property string categoryFormRevision: ""
    property int pickerIndex: -1
    property string pickerFeedback: ""
    property string categoryEditText: ""
    property bool categorySaving: false
    property var categoryMenuEntry: ({})
    property string categorySelection: ""
    property string categoryReveal: ""
    property string categorySort: "ascending"
    property var categoryVisitAdditions: []
    function categoryRows() {
        let rows=(s.categories||[]).concat(s.accountCategories||[]).filter(function(c){return !c.deleted && ((categoryAction==="rename" && c.id===categoryFormId) || ((showArchivedCategories.checked || !c.archived) && (c.id===categoryReveal || (c.path+" "+(c.aliases||"")).toLowerCase().indexOf(catalogSearch.text.toLowerCase())>=0)))})
        rows=sortedCategories(rows,categorySort)
        let additions=categoryVisitAdditions
        rows=rows.filter(c=>additions.indexOf(c.id)<0).concat(additions.map(id=>rows.find(c=>c.id===id)).filter(c=>!!c))
        return rows.concat(categoryAction==="create"?[{id:"",path:"",pending:true}]:[])
    }
    function revealCategorySelection() {
        Qt.callLater(function(){
            for(let i=0;i<catalogList.count;i++)if(catalogList.model[i].id===categorySelection) {
                catalogList.currentIndex=i;catalogList.positionViewAtIndex(i,ListView.Contain);break
            }
        })
    }
    function sortCategories(order) {
        guard(function(){categoryVisitAdditions=[];categorySort=order;revealCategorySelection()})
    }
    function loadCategoryForm() {
        categoryAction="";categoryDirty=false;categorySaving=false
    }
    function focusCategoryEditor() {
        Qt.callLater(function(){
            for(let i=0;i<catalogList.count;i++) {
                let c=catalogList.model[i]
                if((categoryAction==="create" && c.pending) || (categoryAction==="rename" && c.id===categoryFormId)) {
                    catalogList.positionViewAtIndex(i,ListView.Contain)
                    Qt.callLater(function(){let row=catalogList.itemAtIndex(i);if(row)row.focusEditor()})
                    break
                }
            }
        })
    }
    function newCategory() {
        categoryFormId="";categoryFormRevision=s.catalogRevision||"";categoryEditText="";categoryAction="create";categoryDirty=true
        focusCategoryEditor()
    }
    function renameCategory(c) {
        categoryFormId=c.id;categoryFormRevision=s.catalogRevision||"";categoryEditText=c.name;categoryAction="rename";categoryDirty=true
        focusCategoryEditor()
    }
    function cancelCategoryEdit() {
        loadCategoryForm();pendingAction=null
    }
    function finishCategoryEdit() {
        if(!categoryDirty || categorySaving)return
        if(categoryAction==="create" && categoryEditText.length===0) {
            let next=pendingAction;pendingAction=null;loadCategoryForm();if(next)guard(next)
            return
        }
        saveCategoryForm()
    }
    function saveCategoryForm(action) {
        if(categorySaving || workflow.busy)return
        categorySaving=true
        workflow.command("preview_category",{action:action||categoryAction,id:categoryFormId,revision:categoryFormRevision,
            name:categoryEditText})
    }
    function setCategoryIncome(c, income) {
        guard(function(){
            categoryFormId=c.id;categoryFormRevision=s.catalogRevision||"";categoryAction="set_income";categorySaving=true
            workflow.command("apply_category",{id:c.id,revision:categoryFormRevision,income:income})
        })
    }
    function categoryMenuAction(action) {
        let c=categoryMenuEntry
        guard(function(){
            if(action==="rename")renameCategory(c)
            else {categoryFormId=c.id;categoryFormRevision=s.catalogRevision||"";categoryEditText=c.name;saveCategoryForm(action)}
        })
    }
    function openCategoryPicker(index) {
        pickerIndex=index;let row=splitModel.get(index);unmappedCategory.text=row.category;categorySearch.clear();categoryPicker.open()
    }
    property var pendingMerge: null
    property string mergeHint: ""
    function originLink(allocationId) {
        let origins=selected.transferOrigins||[]
        for(let i=0;i<origins.length;i++) if(origins[i].allocation===allocationId) return origins[i].link||""
        return ""
    }
    function allocationChoice(batch, ordinal) {
        return {account:s.accountId,batch:batch,ordinal:ordinal,allocation:""}
    }
    function mergeFields(choice, other) {
        return {leftAccount:choice.account,leftBatch:choice.batch,leftOrdinal:choice.ordinal,leftAllocation:choice.allocation||"",
            rightAccount:other.account,rightBatch:other.batch,rightOrdinal:other.ordinal,rightAllocation:other.allocation||""}
    }
    function mergeSelected() {
        if(workflow.busy || !s.active || s.readOnly || !s.transfersSupported) return
        let rows=s.selection||[]
        if(rows.length===1 && pendingMerge) {
            let saved=pendingMerge
            pendingMerge=null;mergeHint=""
            transferCommand("transfer_merge",mergeFields(saved,allocationChoice(rows[0].batch,rows[0].ordinal)))
            return
        }
        if(rows.length===1) {
            pendingMerge=allocationChoice(rows[0].batch,rows[0].ordinal)
            mergeHint="Choose the transaction in the other account, then choose Link to other account again"
            return
        }
        pendingMerge=null
        mergeHint="Select one transaction, then choose Link to other account."
    }
    function deletionCount(n, singular, plural) {
        return n+" "+(n===1?singular:plural)
    }
    function removeSelected() {
        guard(function(){
            if(!(s.selectionCount>0))return
            deleteSelectionRequest={selected:(s.selection||[]).map(r=>({batch:r.batch,ordinal:r.ordinal})),account:s.accountId,generation:s.ledgerEditGeneration,deleteCounterparts:false}
            ledgerContext.close();workflow.command("preview_deletion",deleteSelectionRequest)
        })
    }
    property var deleteSelectionRequest:null
    function confirmTransactionDeletion(keepOther, deleteOther) {
        deleteSelectionRequest.keepCounterpart=keepOther
        deleteSelectionRequest.deleteCounterparts=deleteOther
        captureLedgerView("selected-edit")
        deleteSelectionDialog.close()
        workflow.command("delete_selection",deleteSelectionRequest)
    }
    HelpDialog {
        helpTarget: "help:add-correct-transactions#change-a-selection-or-delete-entries"
        id:deleteSelectionDialog;objectName:"deleteSelectionDialog";title:linked?"Delete linked transaction?":"Delete selected transactions?";modal:true;anchors.centerIn:parent;width:Math.min(640,window.width-40)
        readonly property var preview: s.deletionPreview||{}
        readonly property bool linked: !!preview.links
        contentItem:ColumnLayout {
            Label {objectName:"deleteSelectionCount";Layout.fillWidth:true;wrapMode:Text.Wrap;visible:!deleteSelectionDialog.linked;text:"Delete "+deletionCount((s.deletionPreview||{}).removed||0,"transaction?","transactions?")}
            Label {objectName:"deleteSelectionSkipped";Layout.fillWidth:true;wrapMode:Text.Wrap;visible:((s.deletionPreview||{}).skipped||0)>0;text:deletionCount((s.deletionPreview||{}).skipped||0,"linked transaction stays in this account.","linked transactions stay in this account.")}
            Label {
                objectName:"deleteLinkedCounterpart";Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                visible:deleteSelectionDialog.linked
                text: {
                    const other=deleteSelectionDialog.preview
                    return "Other entry in "+other.otherAccount+"\n"+[other.otherDate,other.otherPayee,other.otherAmount].filter(Boolean).join(" · ")
                }
            }
            ScrollView {
                id:deleteImpactScroll;Layout.fillWidth:true;Layout.preferredHeight:Math.min(180,deletionImpacts.implicitHeight);clip:true
                Label {
                    id:deletionImpacts;objectName:"deletionImpacts";width:deleteImpactScroll.availableWidth;wrapMode:Text.Wrap;textFormat:Text.PlainText
                    text: {
                        const preview=deleteSelectionDialog.preview
                        if(!deleteSelectionDialog.linked)return preview.keep||""
                        return "Keep the other entry as "+preview.otherCategory+".\n"+preview.keep+
                            "\n\nDelete both entries.\n"+preview.both
                    }
                }
            }
            Label {
                Layout.fillWidth:true;wrapMode:Text.Wrap
                visible:deleteSelectionDialog.linked && !!deleteSelectionDialog.preview.otherImported
                text:"Delete both removes the other bank transaction from the ledger. Its original import record stays in this file."
            }
        }
        footer:DialogButtonBox {
            Button {text:"Cancel";onClicked:deleteSelectionDialog.close()}
            Button {objectName:"confirmDeleteSelection";text:"Delete";visible:!deleteSelectionDialog.linked;enabled:!workflow.busy;onClicked:confirmTransactionDeletion(false,false)}
            Button {objectName:"confirmKeepLinkedEntry";text:"Delete and keep other entry";visible:deleteSelectionDialog.linked;enabled:!workflow.busy;onClicked:confirmTransactionDeletion(true,false)}
            Button {objectName:"confirmDeleteBothEntries";text:"Delete both entries";visible:deleteSelectionDialog.linked;enabled:!workflow.busy;onClicked:confirmTransactionDeletion(false,true)}
        }
    }
    function accountForName(name) {
        let matches=(s.accountAliases||[]).filter(function(a){return workflow.accountNameMatches(a.name,name)})
        if(!matches.length)return ""
        if(matches.some(function(a){return a.accountId!==matches[0].accountId}))return "ambiguous"
        return matches[0].accountId
    }
    function chooseCategory(id,path) {
        let account=accountForName(path)
        if(account) {
            if(account==="ambiguous"){pickerFeedback="This alias identifies more than one account. Review the account mapping.";return}
            if(pickerIndex===-2){pickerFeedback="Rules cannot create account transfers. Use the transfer workflow.";return}
            if(account===s.accountId){pickerFeedback="A transfer must go to a different account.";return}
            chooseAccountDestination(account);return
        }
        if(pickerIndex===-2) { ruleCategoryId=id||""; writeRule(); categoryPicker.close(); return }
        if(pickerIndex<0 || pickerIndex>=splitModel.count)return
        let split=splitModel.get(pickerIndex)
        let link=originLink(split.allocationId)
        if(link && !committedEditing && !manualTransferEditor) {
            categoryPicker.close()
            transferCommand("transfer_retarget",{link:link,batch:selected.batch,ordinal:selected.ordinal,allocation:split.allocationId,mode:0,categoryId:id||"",categoryPath:path||""})
            return
        }
        splitModel.setProperty(pickerIndex,"category",path)
        splitModel.setProperty(pickerIndex,"categoryId",id)
        splitModel.setProperty(pickerIndex,"bindingRevision",id?(s.catalogRevision||""):"")
        splitModel.setProperty(pickerIndex,"categoryDisplay",id?path:path?"Unmapped: "+path:"Uncategorized")
        if(manualTransferEditor || selected.newManual)splitModel.setProperty(pickerIndex,"transferAccount","0")
        splitModel.setProperty(pickerIndex,"categoryTouched",true);dirty=true;categoryPicker.close();if(!selected.newManual)saveEditor()
    }
    function chooseAccountDestination(accountId) {
        if(pickerIndex<0 || pickerIndex>=splitModel.count) return
        let split=splitModel.get(pickerIndex)
        if(manualTransferEditor || selected.newManual) {
            const account=(s.accountCategories||[]).find(function(item){return item.accountId===accountId})
            if(selected.newManual && (!account || account.archived || accountId===s.accountId || account.currencyDefinition!==s.currencyDefinition)) {
                pickerFeedback="Choose an active account that uses the same currency."
                return
            }
            splitModel.setProperty(pickerIndex,"category","")
            splitModel.setProperty(pickerIndex,"categoryId","")
            splitModel.setProperty(pickerIndex,"bindingRevision","")
            splitModel.setProperty(pickerIndex,"categoryDisplay",account?account.path+" [Account]":"")
            splitModel.setProperty(pickerIndex,"categoryTouched",true)
            splitModel.setProperty(pickerIndex,"transferAccount",accountId)
            dirty=true;categoryPicker.close();if(!selected.newManual)saveEditor()
            return
        }
        let link=originLink(split.allocationId)
        let stamp=workflow.newIdentity()
        categoryPicker.close()
        transferCommand("transfer_retarget",{link:link||stamp,batch:selected.batch,ordinal:selected.ordinal,allocation:split.allocationId,mode:1,destination:accountId,generatedBatch:"~transfer-"+stamp+"-destination"})
    }
    property bool editorClosed: false
    property Item ledgerEditorHost: null
    property var editView: null
    property var editFocus: null
    property bool committedEditing: false
    readonly property bool manualTransferEditor: !!selected.manualTransferEditable && !s.readOnly
    property bool editEnabled: (!!selected.editable || (committedEditing && !!selected.canCorrect) || manualTransferEditor) && !s.readOnly
    readonly property bool transferDateOnly: !!selected.transferDateEditable && !s.readOnly
    function usesTextUndo(item) {
        return !!item && typeof item.undo === "function" && !(!dirty &&
            ((item===editDate && transferDateOnly) || (manualTransferEditor && item.objectName!=="" && editorField(editor,item.objectName)===item)))
    }
    property bool dirty: false
    property bool manualSplitAmounts: false
    property int automaticSplitIndex: -1
    property string remainderAllocation: ""
    property string splitEditMessage: ""
    property string splitSum: ""
    property var pendingAction: null
    property bool allowClose: false
    property bool closingRequested: false
    property bool commitBeforeQuit: false
    property bool commitAfterReview: false
    property bool installAfterQuit: false
    property bool updateCheckStarted: false
    property string pendingUpdateKind: ""
    function showUpdateResult() {
        if(pendingUpdateKind==="") return
        if(workflow.busy || startupPending || !!s.unlockRequired || closingRequested) return
        const kind=pendingUpdateKind
        pendingUpdateKind=""
        if(kind==="update") updateAvailableDialog.open()
        else if(kind==="message") updateStatusDialog.open()
    }
    function requestCommit() {
        if(s.reviewReady===false){commitAfterReview=true;workflow.command("review_load");return}
        if((s.reviewQuestions||[]).some(question=>question.kind!=="notice") || (s.acceptanceWarnings||[]).length>0)acceptanceDialog.open()
        else workflow.command("commit")
    }
    function beginQuit(skipAudit) {
        if(closingRequested || workflow.busy){
            if(!closingRequested) installAfterQuit=false
            return
        }
        if(!workflow.saveWindowPosition(window)){installAfterQuit=false;return}
        closingRequested=true
        workflow.command("close",{skipAudit:skipAudit===true})
    }
    function requestQuit() {
        if((s.newTransactions||0)>0)quitCommit.open()
        else {beginQuit()}
    }
    property bool settingUp: false
    function guard(action) { if (dirty) { pendingAction=action; if(!transferDateOnly && !prepareSplitAmounts() && splitSum!=="")splitMismatch.open();else unsaved.open() } else if(categoryDirty || categorySaving) {pendingAction=action;finishCategoryEdit()} else if(rulesDirty) {pendingAction=action;showRulesLeave()} else if(reportsWorkspace.dirty) {reportsWorkspace.requestLeave(action)} else action() }
    function dismiss(dialog) { guardHandoff=true; dialog.close(); Qt.callLater(function(){guardHandoff=false}) }
    function addTransaction() {guard(function(){editorClosed=false;workflow.command("begin_manual")})}
    function discardEditor(next) {
        if(selected.newManual){dirty=false;pendingAction=next||null;workflow.command("cancel_manual")}
        else {loadEditor();if(next)guard(next)}
    }
    function loadEditor() {
        let d=selected.draft
        manualSplitAmounts=!!(d && d.manualSplitAmounts);splitEditMessage="";splitSum=""
        automaticSplitIndex=-1;remainderAllocation=d?(d.remainderAllocation||""):""
        splitModel.clear()
        if (d) {
            editDate.text=d.date; editPayee.text=d.payee; editMemo.text=d.memo; editTotal.text=d.total
            for(let a of d.splits) splitModel.append(Object.assign({},a,{transferAccount:""}))
            if(!manualSplitAmounts){
                let candidates=d.splits.map(function(a){return {amount:a.amount,transferAmount:!!a.transferAmount || !!originLink(a.allocationId)}})
                automaticSplitIndex=remainderAllocation!==""?d.splits.findIndex(a=>a.allocationId===remainderAllocation):workflow.chooseSplitRemainder(d.total,candidates,d.currencyDefinition)
                if(automaticSplitIndex>=0 && candidates[automaticSplitIndex].transferAmount)automaticSplitIndex=-1
                if(automaticSplitIndex>=0)remainderAllocation=d.splits[automaticSplitIndex].allocationId
                else manualSplitAmounts=true
            }
        }
        dirty=!!selected.newManual;committedEditing=!!selected.canCorrect;payeeTouched=false;memoTouched=false;restoringImportedText=false
    }
    // Inspect the outer syntax without treating quoted text, escaped symbols or
    // character classes as anchors/alternation. Matching still belongs to PCRE2.
    function patternShape(body) {
        let depth=0, quoted=false, inClass=false, classStart=0
        let alternative=false, endAnchor=false, outerEnd=-1
        for(let i=0;i<body.length;++i) {
            let c=body[i]
            if(quoted){if(c==="\\" && body[i+1]==="E"){quoted=false;++i}continue}
            if(c==="\\"){if(body[i+1]==="Q")quoted=true;++i;continue}
            if(inClass){if(c==="]" && i>classStart)inClass=false;continue}
            if(c==="["){inClass=true;classStart=i+1;if(body[i+1]==="^")++classStart;continue}
            if(c==="(")++depth
            else if(c===")"){--depth;if(depth===0 && outerEnd<0)outerEnd=i}
            else if(c==="|" && depth===0)alternative=true
            else if(c==="$" && depth===0 && i===body.length-1)endAnchor=true
        }
        return {alternative:alternative,endAnchor:endAnchor,complete:!quoted && !inClass && depth===0,
            wrapped:body.startsWith("^(?:") && outerEnd===body.length-2 && endAnchor}
    }
    function wholeRecognized(expr) {
        let body=expr.startsWith("(?-i)")?expr.slice(5):expr, shape=patternShape(body)
        return shape.complete && body.startsWith("^") && shape.endAnchor && !shape.alternative
    }
    property bool switchingRulesAccount: false
    property bool ruleApplyAllAccounts: true
    readonly property var rulesAccountChoices: {const source=s.accounts||[];const rows=[{id:"*",name:"All accounts"}];for(let i=0;i<source.length;++i)rows.push(source[i]);return rows}
    readonly property string rulesAccountName: ((s.accounts||[]).find(a=>a.id===s.accountId)||{}).name||"Choose account"
    readonly property string rulesApplyScopeName: ruleApplyAllAccounts?"All accounts":rulesAccountName
    readonly property bool rulePendingRemoval: {let generation=ruleEditGeneration;return ruleIndex>=0 && ruleIndex<ruleModel.count && !!ruleModel.get(ruleIndex).pendingDelete}
    readonly property bool ruleCanRun: {let generation=ruleEditGeneration;return ruleIndex>=0 && ruleIndex<ruleModel.count && !rulePendingRemoval && !!ruleModel.get(ruleIndex).ruleOn}
    function ruleMatchesSearch(row) {
        if(!row)return false
        const query=ruleSearch.text.toLowerCase()
        return !query || (row.label+" "+row.expression+" "+actionSummary(row)).toLowerCase().includes(query)
    }
    readonly property bool anyRuleMatchesSearch: {
        let generation=ruleEditGeneration
        if(ruleSync || !ruleSearch.text)return true
        for(let i=0;i<ruleModel.count;i++)if(ruleMatchesSearch(ruleModel.get(i)))return true
        return false
    }
    function selectRulesAccount(index) {
        const account=(s.accounts||[])[index]
        if(!account || account.id===s.accountId || workflow.busy)return
        rulePreviewKey="";switchingRulesAccount=true
        workflow.command("select_account",{id:account.id})
    }
    function ruleRow(rule) {
        let copy=Object.assign({payeeTemplate:"",memoTemplate:"",categoryId:"",inheritParent:false,label:"",expression:"",scope:"transaction",input:"payee"}, rule||{})
        copy.pendingDelete=false
        copy.ruleOn=!!rule.enabled
        delete copy.enabled
        return copy
    }
    function loadRulesForm() {
        ledgerRuleDraftId="";returnAfterRuleApply=false
        ruleSync=true; ruleModel.clear()
        const rows=(s.rules||[]).map(ruleRow)
        setRuleBaseline(rows.map(ruleImage))
        if(rows.length)ruleModel.append(rows)
        ruleMovedIds=({})
        ruleIndex=-1; ruleCategoryId=""; rulesDirty=false; ruleSync=false;ruleEditGeneration++
    }
    function showRulesPage() {
        if(currentPage==="rules") return
        ruleApplyAllAccounts=true;rulePreviewKey=""
        rememberAccountViewport()
        pushNavigation("rules")
    }
    function rulesImage() {
        let rows=[]
        for(let i=0;i<ruleModel.count;i++)if(!ruleModel.get(i).pendingDelete)rows.push(ruleImage(ruleModel.get(i)))
        return rows
    }
    function writeRule() {
        if(ruleSync || ruleIndex<0 || ruleIndex>=ruleModel.count) return
        ruleValidationError=""
        let inherit=false
        ruleModel.setProperty(ruleIndex,"label",ruleLabel.text)
        ruleModel.setProperty(ruleIndex,"expression",ruleExpression.text)
        ruleModel.setProperty(ruleIndex,"scope",ruleScope.currentIndex===1?"split":"transaction")
        ruleModel.setProperty(ruleIndex,"input",ruleInput.currentIndex===1?"memo":ruleInput.currentIndex===2?"category":"payee")
        ruleModel.setProperty(ruleIndex,"payeeTemplate",ruleScope.currentIndex===1?"":rulePayeeTemplate.text)
        ruleModel.setProperty(ruleIndex,"memoTemplate",ruleMemoTemplate.text)
        ruleModel.setProperty(ruleIndex,"inheritParent",inherit)
        ruleModel.setProperty(ruleIndex,"categoryId",inherit?"":ruleCategoryId)
        updateRulesDirty()
    }
    function openRule(index) {
        ruleValidationError=""
        if(index<0 || index>=ruleModel.count) {ruleIndex=-1; return}
        ruleIndex=index; let r=ruleModel.get(index); ruleSync=true
        ruleLabel.text=r.label||""; ruleExpression.text=r.expression||""
        ruleScope.currentIndex=r.scope==="split"?1:0
        ruleInput.currentIndex=r.input==="memo"?1:r.input==="category"?2:0
        rulePayeeTemplate.text=r.payeeTemplate||""; ruleMemoTemplate.text=r.memoTemplate||""
        ruleCategoryId=r.categoryId||""
        ruleCategoryField.resetText()
        ruleCaseSensitive.checked=(r.expression||"").startsWith("(?-i)")
        ruleWholeField.checked=wholeRecognized(r.expression||"")
        ruleAssistNote.text=""; ruleSync=false;rulePreviewKey="";revealRuleEditor()
    }
    function setCase(on) {
        let expr=ruleExpression.text
        if(on) { if(!expr.startsWith("(?-i)")) expr="(?-i)"+expr }
        else if(expr.startsWith("(?-i)")) {
            let rest=expr.slice(5)
            if(rest.indexOf("(?i)")>=0 || rest.indexOf("(?-i)")>=0) { ruleAssistNote.text="Another case flag remains. Edit the expression."; ruleSync=true; ruleCaseSensitive.checked=true; ruleSync=false; return }
            expr=rest; ruleAssistNote.text=""
        }
        if(expr!==ruleExpression.text) ruleExpression.text=expr
        syncAssist();writeRule()
    }
    function setWhole(on) {
        let expr=ruleExpression.text
        let prefix=expr.startsWith("(?-i)")?"(?-i)":""
        let body=prefix?expr.slice(5):expr
        let shape=patternShape(body)
        if(!shape.complete){ruleAssistNote.text="Complete the pattern before changing Whole field.";syncAssist();return}
        if(on && !wholeRecognized(expr)) {
            if(shape.alternative)body="(?:"+body+")"
            else {if(body.startsWith("^"))body=body.slice(1);if(shape.endAnchor)body=body.slice(0,-1)}
            expr=prefix+"^"+body+"$"
        } else if(!on && wholeRecognized(expr))expr=prefix+(shape.wrapped?body.slice(4,-2):body.slice(1,-1))
        ruleAssistNote.text=""
        if(expr!==ruleExpression.text) ruleExpression.text=expr
        syncAssist();writeRule()
    }
    function syncAssist() { ruleSync=true; ruleCaseSensitive.checked=ruleExpression.text.startsWith("(?-i)"); ruleWholeField.checked=wholeRecognized(ruleExpression.text); ruleSync=false }
    function newRule() {
        if(!canAddRule) return
        ruleModel.append(ruleRow({id:workflow.newIdentity(),enabled:true}))
        updateRulesDirty();ruleSearch.clear(); openRule(ruleModel.count-1)
    }
    function moveRule(index, next) {
        if(index<0 || index>=ruleModel.count || next<0 || next>=ruleModel.count || index===next) return
        let moved=Object.assign({},ruleMovedIds);moved[ruleModel.get(index).id]=true;ruleMovedIds=moved
        ruleModel.move(index,next,1)
        if(ruleIndex===index) ruleIndex=next
        else if(index<ruleIndex && ruleIndex<=next) --ruleIndex
        else if(next<=ruleIndex && ruleIndex<index) ++ruleIndex
        updateRulesDirty()
    }
    Dialog {
        id:moveRuleDialog;objectName:"moveRuleDialog"
        title:"Move rule";modal:true;anchors.centerIn:parent
        width:Math.min(400,window.width-40)
        closePolicy:Popup.CloseOnEscape
        property int sourceIndex: -1
        property string ruleId: ""
        property string ruleName: ""
        function present(index) {
            const row=ruleModel.get(index)
            sourceIndex=index
            ruleId=row.id
            ruleName=row.label||"Rule "+(index+1)
            rulePosition.text=String(index+1)
            open()
        }
        onOpened:{rulePosition.forceActiveFocus();rulePosition.selectAll()}
        function submit() {
            if(!confirmMove.enabled || currentPage!=="rules" || sourceIndex>=ruleModel.count ||
               ruleModel.get(sourceIndex).id!==ruleId)return
            const next=Number(rulePosition.text)-1
            close()
            moveRule(sourceIndex,next)
            ruleRevealTimer.stop()
            Qt.callLater(function(){
                if(currentPage!=="rules")return
                ruleRows.forceLayout()
                const row=ruleRepeater.itemAt(next)
                if(!row || !row.visible)return
                const flick=rulesPage.contentItem
                const y=row.mapToItem(flick.contentItem,0,0).y
                flick.contentY=Math.max(0,Math.min(y-rulesPage.availableHeight/3,flick.contentHeight-rulesPage.availableHeight))
            })
        }
        ColumnLayout {
            width:parent.width;spacing:12
            Label {text:moveRuleDialog.ruleName;textFormat:Text.PlainText;elide:Text.ElideRight;Layout.fillWidth:true;Layout.minimumWidth:0}
            RowLayout {
                Label {text:"Move to position"}
                NavigableTextField {
                    id:rulePosition;objectName:"rulePosition";Layout.preferredWidth:80
                    Accessible.name:"Move to position";Accessible.description:"1 to "+ruleModel.count
                    inputMethodHints:Qt.ImhDigitsOnly
                    readonly property bool valid:/^[0-9]+$/.test(text) && Number(text)>=1 && Number(text)<=ruleModel.count
                    onAccepted:moveRuleDialog.submit()
                }
                Label {text:"of "+ruleModel.count}
            }
            Label {visible:!rulePosition.valid && rulePosition.text.length>0;text:"Enter a number from 1 to "+ruleModel.count+".";color:theme.error}
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {objectName:"cancelMoveRule";text:"Cancel";onClicked:moveRuleDialog.close()}
                Button {
                    id:confirmMove;objectName:"confirmMoveRule";text:"Move"
                    enabled:!workflow.busy && rulePosition.valid && Number(rulePosition.text)!==moveRuleDialog.sourceIndex+1
                    onClicked:moveRuleDialog.submit()
                }
            }
        }
    }
    function toggleRule(index) { let row=ruleModel.get(index); if(!row) return; ruleModel.setProperty(index,"ruleOn",!row.ruleOn); updateRulesDirty() }
    function deleteRule(index) {
        if(workflow.busy || index<0 || index>=ruleModel.count)return
        const row=ruleModel.get(index)
        if(!savedRule(row.id))return
        deleteRuleDialog.ruleId=row.id
        deleteRuleDialog.ruleName=row.label||"Unnamed rule"
        deleteRuleDialog.open()
    }
    Dialog {
        id:deleteRuleDialog;objectName:"deleteRuleDialog"
        property string ruleId: ""
        property string ruleName: ""
        title:"Delete rule?";modal:true;anchors.centerIn:parent
        width:Math.min(480,window.width-40)
        closePolicy:Popup.CloseOnEscape
        ColumnLayout {
            width:parent.width;spacing:16
            Label {text:'Delete rule “'+deleteRuleDialog.ruleName+'”?';textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {objectName:"confirmDeleteRule";text:"Delete rule";enabled:!workflow.busy;onClicked:{
                    const id=deleteRuleDialog.ruleId
                    if(!savedRule(id))return
                    ruleSavingAll=false;ruleSavingId=id
                    deleteRuleDialog.close()
                    workflow.command("rules_save",{rules:ruleBaseline.filter(r=>r.id!==id)})
                }}
                Button {objectName:"keepRule";text:"Keep rule";onClicked:deleteRuleDialog.close()}
            }
        }
    }
    function copyRemoved(id) {
        if(!canAddRule) return
        let tomb=null
        for(let item of (s.ruleTombstones||[])) if(item.id===id) tomb=item
        if(!tomb) return
        ruleModel.append(ruleRow({id:workflow.newIdentity(),label:tomb.label||"",enabled:true,scope:tomb.scope,input:tomb.input,expression:tomb.expression||"",payeeTemplate:tomb.payeeTemplate||"",memoTemplate:tomb.memoTemplate||"",categoryId:tomb.categoryId||"",inheritParent:!!tomb.inheritParent}))
        updateRulesDirty();ruleSearch.clear(); openRule(ruleModel.count-1)
    }
    function actionSummary(rule) {
        if(!rule) return "No action yet"
        let parts=[]
        if(rule.payeeTemplate) parts.push("payee "+rule.payeeTemplate)
        if(rule.memoTemplate) parts.push("memo "+rule.memoTemplate)
        if(rule.inheritParent) parts.push("inherit parent")
        else if(rule.categoryId) { let cat=(s.categoryById||{})[rule.categoryId]||{}; parts.push(cat.path||rule.categoryId) }
        return parts.length?parts.join("; "):"No action yet"
    }
    function acceptRuleCategory() {
        if(ruleIndex<0 || ruleModel.get(ruleIndex).pendingDelete)return true
        let match=ruleCategoryField.model.find(c=>workflow.categoryNameMatches(c.path,ruleCategoryField.text))
        if(!match){ruleValidationError="Choose an existing category.";return false}
        ruleValidationError=""
        if(ruleCategoryId!==match.id){ruleCategoryId=match.id;writeRule()}
        return true
    }
    function previewThisRule() {
        if(ruleIndex<0 || ruleModel.get(ruleIndex).pendingDelete || !acceptRuleCategory()) return
        rulePreviewSingle=true; previewAccountRules()
    }
    function previewAccountRules() {
        if(!acceptRuleCategory())return
        let args={accountScope:true,allAccounts:ruleApplyAllAccounts,newOnly:ruleTransactionScope.currentIndex===1,replaceManual:false,unsaved:rulePreviewSingle?ruleChanged(ruleIndex):rulesDirty,singleRule:rulePreviewSingle}
        if(rulePreviewSingle){
            const row=ruleModel.get(ruleIndex)
            args.rule=row.id
            if(args.unsaved) {
                args.rules=[ruleImage(row)]
                if(ruleMovedIds[row.id])args.editorPosition=selectedRulePosition(row)
            }
        }
        else if(rulesDirty)args.rules=rulesImage()
        rulePendingPreviewKey=rulesPreviewKey();rulePreviewKey=""
        workflow.command("rules_preview",args)
    }
    function ruleTargets() {
        const splits=(selected.draft||{}).splits||[]
        let targets=[{index:-1,label:"Transaction (payee)",rules:[],creatable:!selected.manual}]
        if(splits.length>1)for(let i=0;i<splits.length;i++)targets.push({index:i,label:"Split "+(i+1)+" (memo) · "+splits[i].amount+" · "+splits[i].memo,rules:[],creatable:splits[i].sourceOrdinal>=0})
        for(const assignment of selected.ruleAssignments||[]) {
            if(!assignment.available)continue
            const index=assignment.scope==="split" && splits.length>1?assignment.allocation:-1
            const target=targets.find(t=>t.index===index)
            if(target && !target.rules.some(r=>r.rule===assignment.rule))target.rules.push(assignment)
        }
        return targets
    }
    function ruleCreateChoices() {return ruleTargets().filter(t=>t.creatable && !t.rules.length)}
    function ruleChoices() {
        let choices=[]
        for(const target of ruleTargets())for(const rule of target.rules)choices.push({rule:rule.rule,label:target.label+" · "+rule.label})
        return choices
    }
    function transactionRuleAction() {
        const choices=ruleCreateChoices()
        if(choices.length===1)createRuleTarget(choices[0].index)
        else if(choices.length>1)ruleSplitDialog.open()
    }
    function createRuleTarget(index) {ruleSplitDialog.close();if(index<0)createFromSource("payee");else createFromSource("memo",index)}
    function editTransactionRule() {
        const choices=ruleChoices()
        if(choices.length===1)editMatched(choices[0].rule)
        else if(choices.length>1)matchedRuleDialog.open()
    }
    // Preview and Save use the same position among saved neighbours. Other
    // unsaved definitions and edits stay out of both operations.
    function selectedRulePosition(row) {
        const savedPosition=ruleBaseline.findIndex(r=>r.id===row.id)
        if(savedPosition>=0 && !ruleMovedIds[row.id])return savedPosition
        for(let i=ruleIndex+1;i<ruleModel.count;i++) {
            const id=ruleModel.get(i).id
            if(!savedRule(id))continue
            const before=ruleBaseline.findIndex(r=>r.id===id)
            return savedPosition>=0 && savedPosition<before?before-1:before
        }
        return ruleBaseline.length-(savedPosition>=0?1:0)
    }
    function saveRules(apply) {
        if(ruleIndex<0 || !acceptRuleCategory())return false
        let row=ruleModel.get(ruleIndex)
        let image=ruleBaseline.filter(r=>r.id!==row.id)
        if(!row.pendingDelete)image.splice(selectedRulePosition(row),0,ruleImage(row))
        ruleSavingAll=false;ruleSavingId=row.id
        workflow.command("rules_save",{rules:image,apply:apply===true,rule:row.id,newOnly:ruleTransactionScope.currentIndex===1,allAccounts:ruleApplyAllAccounts})
        return true
    }
    function previewRules() {rulePreviewSingle=false;previewAccountRules()}
    function applyReady() {return !workflow.busy && ruleCanRun && (ruleApplyAllAccounts?(s.accounts||[]).length>0:!!s.accountId)}
    readonly property bool ruleReturnsAfterApply: {
        let generation=ruleEditGeneration
        return navigationIndex>0 && !!ledgerRuleDraftId &&
            ruleIndex>=0 && ruleIndex<ruleModel.count && ruleModel.get(ruleIndex).id===ledgerRuleDraftId
    }
    function applyRules() {
        if(!applyReady() || !acceptRuleCategory())return
        rulePreviewSingle=true
        if(ruleChanged(ruleIndex)){
            returnAfterRuleApply=ruleReturnsAfterApply
            if(!saveRules(true)) returnAfterRuleApply=false
        }
        else {returnAfterRuleApply=false;ruleApplyAfterPreview=true;previewAccountRules()}
    }
    function rulesSaved() {
        let selectedId=ruleIndex>=0?ruleModel.get(ruleIndex).id:""
        const previousIndex=ruleIndex
        let removed=false
        if(ruleSavingAll)loadRulesForm()
        else {
            // Refresh the saved baseline without replacing any other local editor
            // row or its position. Other drafts can remain invalid or reordered.
            setRuleBaseline((s.rules||[]).map(r=>ruleImage(ruleRow(r))))
            for(let i=0;i<ruleModel.count;i++)if(ruleModel.get(i).id===ruleSavingId) {
                let saved=savedRule(ruleSavingId)
                if(saved)ruleModel.set(i,ruleRow(saved))
                else {ruleIndex=-1;ruleModel.remove(i);removed=true}
                break
            }
            let moved=Object.assign({},ruleMovedIds);delete moved[ruleSavingId];ruleMovedIds=moved
        }
        for(let i=0;i<ruleModel.count;i++)if(ruleModel.get(i).id===selectedId){openRule(i);break}
        if(removed && ruleModel.count>0) {
            const draftIndex=newRuleIndex()
            openRule(draftIndex>=0?draftIndex:Math.min(Math.max(0,previousIndex),ruleModel.count-1))
        }
        updateRulesDirty()
        const savedId=ruleSavingId
        const returnToPrevious=returnAfterRuleApply && savedId===ledgerRuleDraftId
        ruleSavingId="";ruleSavingAll=false
        returnAfterRuleApply=false
        if(savedId && savedId===ledgerRuleDraftId) ledgerRuleDraftId=""
        if(rulesLeaving && !rulesDirty){setRulesLeaving(false);let next=pendingAction;pendingAction=null;if(next)guard(next)}
        else if(returnToPrevious && currentPage==="rules" && navigationIndex>0) Qt.callLater(function(){traverseNavigationTo(-1,true)})
    }
    function createFromSource(kind, allocation) {
        if(workflow.busy || !s.rulesSupported || !canAddRule) return
        if(dirty) { pendingAction=function(){createFromSource(kind,allocation)}; unsaved.open(); return }
        if(categoryDirty) { pendingAction=function(){createFromSource(kind,allocation)}; finishCategoryEdit(); return }
        let args={kind:kind}; if(allocation!==undefined) args.allocation=allocation
        workflow.command("rules_prefill",args)
    }
    function editMatched(id) {
        if(workflow.busy) return
        if(dirty) { pendingAction=function(){editMatched(id)}; unsaved.open(); return }
        if(categoryDirty) { pendingAction=function(){editMatched(id)}; finishCategoryEdit(); return }
        if(!rulesDirty) loadRulesForm()
        for(let i=0;i<ruleModel.count;i++) if(ruleModel.get(i).id===id) { openRule(i); showRulesPage(); matchedRuleDialog.close(); return }
    }
    function acceptPrefill() {
        if(!rulesDirty) loadRulesForm()
        if(!canAddRule) return
        let row=s.rulePrefill||{}; if(!row.id) return
        ruleModel.append(ruleRow(row))
        ledgerRuleDraftId=row.id
        updateRulesDirty();ruleSearch.clear(); openRule(ruleModel.count-1); showRulesPage()
        const draftId=row.id
        Qt.callLater(function(){
            if(currentPage==="rules" && ruleReturnsAfterApply && ledgerRuleDraftId===draftId)
                ruleCategoryField.forceActiveFocus()
        })
    }
    function inspectRecord(batch, ordinal) { guard(function(){workflow.command("inspect",{batch:batch,ordinal:ordinal})}) }
    function toggleRecord(batch, ordinal) {
        if(!editorClosed && selected.batch===batch && selected.ordinal===ordinal)
            guard(function(){editorClosed=true;ledger.forceActiveFocus()})
        else inspectRecord(batch,ordinal)
    }
    function rememberEditView() {
        captureLedgerView("edit")
        editView=ledgerViewRestore
        if(editView && (currentPage==="ledger" || reportLedger) && workflow.selectedRowIndex()>=0)editView.editorOffset=ledgerEditorHost?ledger.contentY-ledgerEditorHost.y:0
        ledgerViewRestore=null;ledgerViewKind=""
        let field=window.activeFocusItem
        editFocus=field?{name:field.objectName,position:field.cursorPosition}:null
    }
    function editorField(item,name) {
        if(item.objectName===name)return item
        for(let child of item.children){let found=editorField(child,name);if(found)return found}
        return null
    }
    function restoreEditView() {
        let view=editView,focus=editFocus,pendingFocus=window.activeFocusItem;editView=null;editFocus=null
        Qt.callLater(function(){
            // A new edit takes priority over restoration queued by the last save.
            if(dirty || (window.activeFocusItem!==pendingFocus && window.activeFocusItem && window.activeFocusItem.text!==undefined))return
            ledger.forceLayout()
            if(view){
                // Sorting can move the edited transaction. Follow its identity,
                // retaining its screen offset when possible, not its old index.
                if(view.editorOffset!==undefined && workflow.selectedRowIndex()>=0){
                    let index=workflow.selectedRowIndex()
                    ledger.positionViewAtIndex(index,ListView.Beginning)
                    ledger.forceLayout()
                    let row=ledger.itemAtIndex(index)
                    if(row)ledger.contentY=Math.max(ledger.originY,Math.min(row.y+view.editorOffset,ledger.originY+Math.max(0,ledger.contentHeight-ledger.height)))
                    ledger.positionViewAtIndex(index,ListView.Contain)
                }else restoreViewport(view)
            }
            // A newly materialized row acquires the editor height after the
            // first positioning pass. Settle that layout before restoring focus.
            pendingFocus=window.activeFocusItem
            Qt.callLater(function(){
                if(dirty || (window.activeFocusItem!==pendingFocus && window.activeFocusItem && window.activeFocusItem.text!==undefined))return
                ledger.forceLayout()
                if(view && view.editorOffset!==undefined && workflow.selectedRowIndex()>=0)
                    ledger.positionViewAtIndex(workflow.selectedRowIndex(),ListView.Contain)
                let field=focus && focus.name?editorField(editor,focus.name):null
                if(field){field.forceActiveFocus();if(focus.position!==undefined)field.cursorPosition=focus.position}
            })
        })
    }
    property var pendingUndo: ({})
    function redoEdit() {
        if(!s.canRedoAction || workflow.busy)return
        const target=Object.assign({},s.actionRedo)
        guard(function(){if((s.selectionCount||0)>1){captureLedgerView("selected-edit");editView=null;editFocus=null}else rememberEditView();workflow.command("redo_action",target)})
    }
    function undoEdit() {
        if(!s.canUndoAction || workflow.busy)return
        const target=Object.assign({},s.actionUndo)
        const show=function(){
            const current=s.actionUndo||{}
            if(current.id!==target.id || current.epoch!==target.epoch || current.session!==target.session){workspaceFeedback="The latest action changed. Choose Undo again to review it.";return}
            pendingUndo=target;if((s.selectionCount||0)>1){captureLedgerView("selected-edit");editView=null;editFocus=null}else rememberEditView();if(target.kind===7)actionUndoConfirm.open();else workflow.command("undo_action",target)
        }
        // Undo changes saved transactions, openings and source ownership. Rule,
        // report and category definition drafts remain independent.
        if(dirty){pendingAction=show;if(!transferDateOnly && !prepareSplitAmounts() && splitSum!=="")splitMismatch.open();else unsaved.open()}
        else show()
    }
    HelpDialog {
        id:actionUndoConfirm;objectName:"actionUndoConfirm";helpTarget:"help:add-correct-transactions#undo-a-saved-change";modal:true;anchors.centerIn:parent;width:540
        title:"Undo "+(pendingUndo.label||"action")+"?"
        Label {width:500;wrapMode:Text.Wrap;text:(pendingUndo.count?pendingUndo.count+" transaction"+(pendingUndo.count===1?"":"s")+".\n":"")+(pendingUndo.accounts?"Accounts: "+pendingUndo.accounts+".\n":"")+(pendingUndo.change?pendingUndo.change+"\n":"")+(pendingUndo.kind===7?"Remove the whole import and clear Redo. This cannot be redone; import the file again if needed. Accounts and categories created during import remain.":pendingUndo.kind===2?"Reverse the transaction changes. Saved rules remain.":pendingUndo.kind===6?"Return these transactions to New without changing their amounts.":"Restore the state before this action.")}
        footer:DialogButtonBox {
            Button {objectName:"confirmActionUndo";text:"Undo";onClicked:{actionUndoConfirm.close();workflow.command("undo_action",pendingUndo)}}
            Button {text:"Cancel";onClicked:actionUndoConfirm.close()}
        }
    }
    function selectLedgerRow(row, modifiers) {
        guard(function(){workflow.command("select",{row:row,range:!!(modifiers & Qt.ShiftModifier),toggle:!!(modifiers & (Qt.ControlModifier|Qt.MetaModifier)),firstSearchSelection:!!searchReturn && !searchReturn.chosen})})
    }
    function pressLedgerLine(index, button, modifiers) {
        ledger.forceActiveFocus()
        if(button===Qt.RightButton)openLedgerContext(index)
        else selectLedgerRow(index, modifiers)
    }
    function openLedgerLine(record, mouse) {
        if(mouse.button!==Qt.LeftButton)return
        if(record.batch.length)toggleRecord(record.batch,record.ordinal)
        else editOpening()
    }
    // Page keys move one screen only while the list itself has the key.
    // A text field inside the row keeps Page Up and Page Down.
    function pageLedger(down, modifiers) {
        let item=window.activeFocusItem
        let text=false
        while(item && item!==ledger) {
            if(item instanceof TextInput || item instanceof TextEdit) text=true
            item=item.parent
        }
        if(!item || text) return false
        let top=ledger.indexAt(1, ledger.contentY+1)
        let bottom=ledger.indexAt(1, ledger.contentY+Math.max(1, ledger.height)-1)
        if(top<0) top=0
        if(bottom<0) bottom=top
        let span=Math.max(1, bottom>top ? bottom-top : Math.floor(ledger.height/34))
        let current=s.selectionIndex===undefined?-1:s.selectionIndex
        let origin=current<0?0:current
        let next=down?Math.min(ledger.count-1, origin+span):Math.max(0, origin-span)
        if(ledger.count<1 || next<0) return true
        selectLedgerRow(next, modifiers)
        let limit=Math.max(0, ledger.contentHeight-ledger.height)
        ledger.contentY=down?Math.min(limit, ledger.contentY+ledger.height):Math.max(0, ledger.contentY-ledger.height)
        ledger.positionViewAtIndex(next, ListView.Contain)
        return true
    }
    function restoreImportedValues() {
        if (!editEnabled || workflow.busy) return
        let fields=selected.sourceFields||[]
        if (!fields.some(f=>f.field==="payee")) return
        let value=name=>{let field=fields.find(f=>f.split<0 && f.field===name);return field?field.value:""}
        let restored=[]
        for(let field of fields) {
            if(field.split<0)continue
            if(!restored[field.split]) {
                let old=(selected.draft.splits||[]).find(a=>a.sourceOrdinal===field.split)
                restored[field.split]={category:"",memo:"",amount:"",allocationId:old?old.allocationId:"",
                    categoryId:"",bindingRevision:"",categoryDisplay:"Uncategorized",sourceOrdinal:field.split,
                    categoryTouched:true,memoTouched:false}
            }
            restored[field.split][field.field]=field.value
        }
        editDate.text=value("date");editPayee.text=value("payee");editMemo.text=value("memo");editTotal.text=value("total")
        splitModel.clear()
        for(let part of restored) {
            part.categoryDisplay=part.category||"Uncategorized"
            splitModel.append(part)
        }
        automaticSplitIndex=manualSplitAmounts?-1:restored.findIndex(a=>a.allocationId===remainderAllocation)
        if(automaticSplitIndex<0 && remainderAllocation!=="")manualSplitAmounts=true
        restoringImportedText=true;payeeTouched=false;memoTouched=false;dirty=true
        editDate.forceActiveFocus()
    }
    function removeEditorSplit(index) {
        if(index<0 || index>=splitModel.count || splitModel.count<=1)return
        dirty=true
        if(index===automaticSplitIndex){manualSplitAmounts=true;automaticSplitIndex=-1}
        else if(index<automaticSplitIndex)--automaticSplitIndex
        splitModel.remove(index)
        prepareSplitAmounts()
    }
    function resolveAmount(field, definition) {
        let result=workflow.amountValue(field.text,definition||s.currencyDefinition||"")
        if(result.valid)field.text=result.amount
    }
    function prepareSplitAmounts() {
        splitEditMessage="";splitSum=""
        if(!selected.draft || !selected.draft.currencyDefinition)return true
        let amounts=[]
        for(let i=0;i<splitModel.count;++i)amounts.push(splitModel.get(i).amount)
        const singleManualTransfer=manualTransferEditor && splitModel.count===1
        let result=workflow.splitAmounts(editTotal.text,amounts,singleManualTransfer || (!manualSplitAmounts && automaticSplitIndex>=0),
            selected.draft.currencyDefinition,singleManualTransfer?0:automaticSplitIndex)
        if(!result.valid){splitEditMessage=result.error;return false}
        if(!result.balanced){splitSum=result.sum;splitEditMessage="Splits add up to "+result.sum+". Adjust the split amounts or close the transaction to change its total.";return false}
        editTotal.text=result.total
        for(let i=0;i<splitModel.count;++i)splitModel.setProperty(i,"amount",result.amounts[i])
        return true
    }
    function saveEditor() {
        if(workflow.busy || !dirty)return
        if(transferDateOnly) {
            rememberEditView()
            workflow.command("save",{date:editDate.text,dateOnly:true})
            return
        }
        if(!prepareSplitAmounts()){pendingAction=null;return}
        rememberEditView()
        let splits=[]
        for(let i=0;i<splitModel.count;i++) {let a=splitModel.get(i);splits.push({category:a.category,memo:a.memo,amount:a.amount,categoryId:a.categoryId||"",bindingRevision:a.bindingRevision||"",allocationId:a.allocationId||"",categoryTouched:!!a.categoryTouched,memoTouched:!!a.memoTouched,transferAccount:a.transferAccount||""})}
        workflow.command(selected.newManual?"save_manual":committedEditing?"accept_edit":"save", {remainderAllocation:remainderAllocation,manualSplitAmounts:manualSplitAmounts,kind:"correct",date:editDate.text,payee:editPayee.text,memo:editMemo.text,total:editTotal.text,splits:splits,restoreImportedText:restoringImportedText,payeeTouched:payeeTouched,memoTouched:memoTouched})
    }
    onClosing: function(close) {
        if(allowClose) return
        close.accepted=false
        if(workflow.busy || closingRequested) return
        // Help is a separate window above this one. The quit question is drawn
        // here, so close Help before that question or the close itself.
        if(helpWindowInstance && helpWindowInstance.visible) helpWindowInstance.dismiss()
        guard(requestQuit)
    }
    Dialog {
        id:manualTransferConfirmation
        objectName:"manualTransferConfirmation"
        title:"Break transfer link?"
        modal:true
        anchors.centerIn:parent
        width:Math.min(500,window.width-48)
        onVisibleChanged:window.diagnosticModalChanged(30,visible)
        onRejected:pendingAction=null
        contentItem:Label {text:s.manualTransferConfirmation||"";wrapMode:Text.Wrap;textFormat:Text.PlainText}
        footer:DialogButtonBox {
            Button {objectName:"confirmManualTransfer";text:"Break link and save";DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole}
            Button {objectName:"cancelManualTransfer";text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole}
        }
        onAccepted:workflow.command("save",{confirmManualTransfer:true})
    }
    Connections {
        target: workflow
        // Drop the old delegate index before a smaller filtered model replaces it.
        // The occurrence selection remains in the workflow and is restored below.
        function onModelAboutToBeReset() { ledger.currentIndex=-1 }
        function onChanged() {if(workflow.busy){cancelAccountDrag();captureReviewView()}}
        function onCompleted(action,success) {
            if(success && action==="save" && s.manualTransferConfirmation){
                manualTransferConfirmation.open()
                return
            }
            if(action.startsWith("exchange_"))exchangeFailure=success?"":workflow.error
            if(success && action==="exchange_qif_prepare"){qifExportRows=(s.qifExportAccounts||[]).map(r=>Object.assign({},r));qifExportDialog.open()}
            if(success && action==="exchange_read")prepareDefinitionImport()
            if(success && (action==="exchange_qif_export" || action==="exchange_export" || action==="exchange_import")){qifExportDialog.close();definitionExportDialog.close();definitionImportDialog.close();exchangeResultDialog.title=action==="exchange_import"?"Import complete":"Export saved";exchangeResultDialog.open()}
            const contextInspection=action==="inspect"?ledgerRuleInspection:""
            if(contextInspection){ledgerRuleInspection="";ledgerRuleContextReady=success}
            if(success)ruleValidationError=""
            if(action===importProgressAction) {
                importProgressAction=""
                if(action==="map_import" && !(s.importPlan||[]).length)importMapping.retainChoices=false
                if(!success && action==="resolve_import_categories" && (s.importCategoryDecisions||[]).some(function(d){return d.source===importCategories.source}))importCategories.open()
            }
            if(success && (action==="report_drill" || (action==="report_show" && pendingReportRestore && s.reportLedgerActive))) {
                reportSearchReturn=null;appliedFilter=s.filter||"";search.clearSearch();editorClosed=true
            }
            if(action==="report_show" && pendingReportRestore) {
                const request=pendingReportRestore;pendingReportRestore=null
                if(success)showNavigationDestination(request.index,"reports",request.focusLedger)
            } else if(success && currentPage==="reports" && action==="report_show") {
                const id=s.reportResult.id
                if(navigation[navigationIndex].reportId!==id || navigation[navigationIndex].drill)pushNavigation("reports",id)
            } else if(success && currentPage==="reports" && action==="report_drill") {
                pushNavigation("reports",s.reportResult.id,s.reportDetails.cell)
            }
            if(success && action==="report_leave"){reportSearchReturn=null;appliedFilter=s.filter||"";search.text=appliedFilter;editorClosed=true}
            if(action==="report_leave" && pendingReportNavigation){let next=pendingReportNavigation;pendingReportNavigation=null;if(success)Qt.callLater(next)}
            if(success && action==="preview_import_undo")importUndoConfirm.open()
            if(success && action==="undo_import"){importUndoConfirm.close();importUndoPicker.close();workspaceFeedback=(s.receipt||{}).summary||"Import undone."}
            if(action==="close" && !success && closingRequested){closingRequested=false;closeAuditFailure.open()}
            if(action==="review_load" && commitAfterReview){
                commitAfterReview=false
                if(success) Qt.callLater(requestCommit)
                else {commitBeforeQuit=false;installAfterQuit=false}
            }

            if(success && !contextInspection && (action==="inspect" || (action==="undo_edit" || action==="undo_action" || action==="redo_action") || action==="import"))editorClosed=false
            if(success)workspaceFeedback=action==="review_batch"?"Selected matches merged. Undo reverses the whole batch.":action==="unmerge"?(pendingUnmergeNotice.indexOf("back in")>=0?"Unmerged. The removed row is back.":pendingUnmergeNotice.length?"Unmerged. These are no longer one transfer.":"Unmerged. The transaction that left the ledger is back."):action==="review_answer"?"Review decision saved.":action==="review_undo"?"Review decision undone.":"Ready"
            if(transferMergeAnnounced && action==="review_link_preview"){transferMergeAnnounced=false;if(success && !(s.reviewLinkPreview||{}).common)workspaceFeedback="Payment merged. The extra entry was removed."}
            if(success && action==="review_rejected_merge_preview" && (s.reviewLinkPreview||{}).rejectedMerge){
                pendingTransferMerge=s.reviewLinkPreview
                ledgerTransferMerge.open()
            }
            if(success && action==="change_password"){
                currentPassword.text=""
                newPassword.text=""
                confirmPassword.text=""
                workspaceFeedback=s.passwordNotice||"Password changed."
            }
            if(action==="close"){currentPassword.text="";newPassword.text="";confirmPassword.text=""}

            if(success && ["import","confirm_import_date","confirm_import_destination","map_import","resume"].indexOf(action)>=0)workspaceFeedback=(s.importDestination || (s.importPlan||[]).length>0)?"Choose the import destination.":(s.importFeedback||s.importOutcome||"Import completed.")
            if(success && ["open","unlock"].indexOf(action)>=0 && s.startupImportCleanup)workspaceFeedback="The previous shutdown interrupted an import. That incomplete import has been removed. You can import the file again."
            if(success && action==="resolve_import_categories") {importCategories.close();workspaceFeedback=s.importFeedback||"Imported categories applied.";Qt.callLater(showImportCategories)}
            if(success && ["import","confirm_import_date","confirm_import_destination","map_import","open","unlock","resume"].indexOf(action)>=0)Qt.callLater(showImportCategories)
            if(success && (action==="review_answer" || action==="review_link_preview" || action==="review_batch") && s.reviewFeedback)workspaceFeedback=s.reviewFeedback
            if(success && action==="commit")workspaceFeedback=(s.receipt||{}).summary||"Transactions accepted."
            if(success && action==="assign_transfer_batch")workspaceFeedback="Transfers assigned. Undo reverses the whole batch."
            if(success && action==="release_transfer_batch")workspaceFeedback="Category changed. Undo is available."
            if(success && action==="undo_transfer_assignment")workspaceFeedback="Category change undone."
            if(success && (action==="save" || action==="accept_edit"))workspaceFeedback=s.canUndoEdit?"Edit saved. Undo is available for this session.":"Edit saved."
            if(success && (action==="undo_edit" || action==="undo_action" || action==="redo_action"))workspaceFeedback=action==="redo_action"?"Edit redone.":"Edit undone."
            if(success && action==="apply_bulk")workspaceFeedback=(s.bulkReceipt||{}).summary||"Changes saved."
            if(success && action==="delete_selection"){
                const preview=s.deletionPreview||{}
                const removed=preview.removed||0
                const skipped=preview.skipped||0
                if(preview.links)workspaceFeedback=deleteSelectionRequest && deleteSelectionRequest.deleteCounterparts?
                    "Deleted both entries. Undo is available.":"Deleted the selected entry and kept the other entry. Undo is available."
                else workspaceFeedback="Deleted "+deletionCount(removed,"transaction.","transactions.")+(skipped>0?" "+deletionCount(skipped,"linked transaction stays in this account.","linked transactions stay in this account."):"")
            }
            if(!success){transferMergeAnnounced=false;ruleApplyAfterPreview=false;returnAfterRuleApply=false;rulePreviewKey="";if(ruleValidatingAll){ruleValidatingAll=false;ruleValidationQueue=[];stayInRules();revealRuleEditor()}}
            if(success && action==="rules_reapply_apply")workspaceFeedback=(s.reapplyReceipt||{}).summary||"Rules reapplied."
            if(success && (action==="rules_save" || action==="rules_apply" || action==="rules_account_apply" || action==="rules_account_undo"))workspaceFeedback=(s.ruleReceipt||{}).summary||"Rules updated."
            if(success && action.indexOf("transfer_")===0 && !(s.transferMergePreview||{}).id && (s.transferReceipt||{}).operation)workspaceFeedback="Transfer operation saved."
            if(action==="link_exclusion_save" && success)linkExclusionDialog.close()
            if(action==="link_exclusion_preview" && !success)exclusionPreviewed=false
            if(action==="commit" && commitBeforeQuit) {
                commitBeforeQuit=false
                if(success) Qt.callLater(beginQuit)
                else installAfterQuit=false
            }
            if(["open","unlock","create","close","prepare_create"].indexOf(action)>=0) startupPending=false
            if(action==="open" && success && s.unlockRequired)
                Qt.callLater(function(){if(unlockPassword.visible && !workflow.busy)unlockPassword.forceActiveFocus()})
            if(action==="select_account" && pendingAccountMenu) {
                const request=pendingAccountMenu;pendingAccountMenu=null
                if(success && s.accountId===request.id) accountContext.popup(request.x,request.y)
            }
            if(action==="evidence" && success && !!s.reviewSource)reviewSourceDialog.open()
            if(action==="select_account" && pendingReviewResume) {
                const request=pendingReviewResume;pendingReviewResume=null
                if(success)Qt.callLater(function(){workflow.command("resume",request)})
            }
            if(!s.active) {pendingAccountMenu=null;accountContext.close()}
            if(action==="create" && s.overwriteRequired)overwriteDialog.open()
            ledger.currentIndex=workflow.selectedRowIndex()
            if(action==="select")ledger.currentIndex=s.selectionIndex===undefined?-1:s.selectionIndex
            if (!contextInspection && (action==="inspect" || action==="import" || action==="map_import"))
                Qt.callLater(function(){if(ledger.currentIndex>=0) ledger.positionViewAtIndex(ledger.currentIndex,ListView.Contain)})
            if(!success && (action==="save_manual" || action==="save" || action==="accept_edit" || action==="preview_change" || action==="apply_change" || action==="preview_category" || action==="apply_category" || action==="rules_save" || action==="rules_apply" || action==="rules_account_apply" || action==="rules_account_undo" || action==="rules_discard" || action==="rules_preview")) {if(!rulesLeaving)pendingAction=null}
            if (!s.active || (success && (action==="create" || action==="open" || action==="unlock"))) splitViews=({})
            if(!s.active) {reviewSourceDialog.close();reviewDuplicateRecord=null;acceptanceDialog.close();mappedTransferConfirm.close();importUndoConfirm.close();importUndoPicker.close();importCategories.close();linkExclusionDialog.close();pendingReviewLedger=null;suppressReviewSelectionClear=false;reviewReturnPending=false;addingAccount=false;bulkDialog.close();reapplyDialog.close();changePreview.close();mergePreview.close();categoryPicker.close();setRulesLeaving(false);ledgerRuleDraftId="";returnAfterRuleApply=false;matchedRuleDialog.close();pendingAction=null;pendingMerge=null;mergeHint="";dirty=false;categoryDirty=false;committedEditing=false}
            if(action==="query" && pendingSearch) {
                let change=pendingSearch;pendingSearch=null
                if(success) {
                    appliedFilter=change.filter
                    if(change.start) setSearchReturn(change.start)
                    if(change.clear) {
                        let saved=searchReturn;setSearchReturn(null)
                        if(!saved.chosen) loadEditor()
                        Qt.callLater(function(){
                            if(saved.chosen) {let focus=s.selectionIndex===undefined?ledger.currentIndex:s.selectionIndex;if(focus>=0) ledger.positionViewAtIndex(focus,ListView.Contain)}
                            else restoreViewport(saved)
                        })
                    }
                }
            }
            if(success && action==="inspect" && searchReturn && workflow.selectedRowIndex()>=0)
                searchReturn.chosen=true
            if(success && action==="select" && searchReturn)searchReturn.chosen=true
            if(!s.active || (success && (action==="create" || action==="open" || action==="unlock"))) {
                historyOpenId="";historySelectedKey="";historyAccountSeen=""
                duplicateOriginKey="";duplicateCandidateKey="";pendingDuplicateReveal=null;accountSearchReturn=null;reportSearchReturn=null;pendingSearch=null;appliedFilter="";search.clear();resetNavigation()
                loadCategoryForm();categoryVisitAdditions=[];categorySort="ascending";categorySelection="";categoryReveal="";categoryMenuEntry=({});categoryContext.close()
                ledgerViewRestore=null;ledgerViewKind=""
            }
            if(!success && (action==="preview_category" || action==="apply_category")) {
                categorySaving=false
                if(categoryDirty && s.active)focusCategoryEditor()
            }
            if(!success && action==="select_account"){pendingAccountNavigation=null;pendingCounterpart=null;pendingMissingDestination=null;pendingReviewLedger=null;suppressReviewSelectionClear=false;reviewReturnPending=false;pendingDuplicateReveal=null;switchingRulesAccount=false}
            if(success) {
                if(action==="date_format"){
                    if(search.text===appliedFilter)search.text=s.filter||""
                    appliedFilter=s.filter||""
                    loadEditor()
                }
                if(action==="correct_opening")correctAmount.text=s.opening
                if(action==="select_account" || action==="create_account" || action==="map_import" || action==="group_abort" || action==="archive_account" || action==="delete_account") {
                    addingAccount=false;splitViews={};accountSearchReturn=null;reportSearchReturn=null;pendingSearch=null;appliedFilter=s.filter||"";search.text=appliedFilter
                    if(pendingReviewLedger)++accountViewportRestoreSerial
                    else if(pendingCounterpart){
                        const editDateOnArrival=pendingCounterpart.editDate
                        pendingCounterpart=null
                        if(editDateOnArrival)editorClosed=false
                        Qt.callLater(function(){
                            if(workflow.selectedRowIndex()>=0){
                                ledger.currentIndex=workflow.selectedRowIndex()
                                ledger.positionViewAtIndex(ledger.currentIndex,ListView.Beginning)
                            }
                            if(editDateOnArrival && (transferDateOnly || manualTransferEditor))editDate.forceActiveFocus()
                        })
                    }
                    else if(accountViewports[s.accountId])restoreAccountViewport()
                    if(switchingRulesAccount) {currentPage="rules";let entries=navigation.slice();entries[navigationIndex]={page:"rules",account:s.accountId};navigation=entries}
                    else if(pendingAccountNavigation) {
                        const request=pendingAccountNavigation;pendingAccountNavigation=null
                        showNavigationDestination(request.index,request.page,request.focusLedger)
                    }
                    else pushNavigation("ledger")
                    loadEditor();if(!switchingRulesAccount)loadRulesForm();loadCategoryForm();switchingRulesAccount=false
                    if(pendingReviewLedger){
                        const request=pendingReviewLedger;pendingReviewLedger=null
                        editorClosed=!request.edit
                        reviewDuplicateRecord=request.decide?request:null
                        Qt.callLater(function(){
                            const index=workflow.occurrenceIndex(request.batch,request.ordinal)
                            if(index>=0){
                                ledger.currentIndex=index
                                ledger.positionViewAtIndex(index,request.edit?ListView.Beginning:ListView.Contain)
                            }
                            if(request.edit && selected.importWarning && editEnabled)editPayee.forceActiveFocus()
                        })
                    }
                    if(pendingDuplicateReveal){
                        const request=pendingDuplicateReveal;pendingDuplicateReveal=null
                        duplicateOriginKey=request.origin.key;duplicateCandidateKey=request.row.key===request.origin.key?"":request.row.key
                        currentPage="ledger";editorClosed=true
                        Qt.callLater(function(){const index=workflow.occurrenceIndex(request.row.batch,request.row.ordinal);if(index>=0)ledger.positionViewAtIndex(index,ListView.Contain)})
                    }
                    if(pendingMissingDestination){
                        const request=pendingMissingDestination;pendingMissingDestination=null
                        currentPage="ledger"
                        Qt.callLater(function(){const index=workflow.occurrenceIndex(request.batch,request.ordinal);if(index>=0){ledger.currentIndex=index;ledger.positionViewAtIndex(index,ListView.Contain)}})
                    }
                    if(currentPage==="history")Qt.callLater(function(){workflow.command("history")})
                }
                if(action.indexOf("transfer_")===0 || action==="assign_transfer_batch" || action==="release_transfer_batch" || action==="undo_transfer_assignment")loadEditor()
                if(action==="preview_deletion"){
                    const preview=s.deletionPreview||{}
                    if((preview.removed||0)===0)workspaceFeedback=(preview.skipped||0)>0?"To delete linked transactions, select one at a time. To delete them in bulk, change their transfer categories first, then delete the remaining entries in each account.":"Select transactions to delete."
                    else deleteSelectionDialog.open()
                }
                if(action==="preview_bulk")bulkDialog.open()
                if(action==="apply_bulk"){bulkDialog.close();loadEditor()}
                if(action==="rules_reapply_preview")reapplyDialog.open()
                if(action==="rules_reapply_apply"){reapplyDialog.close();loadEditor()}
                if(action==="preview_account_deletion")deleteAccountDialog.open()
                if(action==="preview_category") {
                    if(s.categoryPreview.clearsHistory)deleteCategoryDialog.open()
                    else workflow.command("apply_category",{preview:s.categoryPreview.id})
                }
                if(action==="apply_category" && categoryAction==="create")categoryVisitAdditions=categoryVisitAdditions.concat([(s.categorySelected||{}).id])
                if(action==="apply_category" && categoryAction==="set_income")categoryVisitAdditions=categoryVisitAdditions.filter(id=>id!==categoryFormId)
                if(action==="category_select" || action==="apply_category")loadCategoryForm()
                if(action==="apply_category") {categorySelection=(s.categorySelected||{}).id||"";categoryReveal=categorySelection;revealCategorySelection();let next=pendingAction;pendingAction=null;categoryDirty=false;if(!dirty)loadEditor();if(next)guard(next)}
                if(action==="preview_change") changePreview.open()
                if(action==="apply_change") dismiss(changePreview)
                if(action==="transfer_merge" && (s.transferMergePreview||{}).id) mergePreview.open()
                if(action==="transfer_merge_apply") dismiss(mergePreview)
                if(["delete_selection","rename_payee_selection","set_memo_selection","restore_imported_selection","begin_manual","cancel_manual","save_manual","undo_manual","inspect","entry_history","import","map_import","group_abort","resume","save","accept_edit","undo_edit","undo_action","redo_action","decide","opening","commit","discard","evidence","create","open","unlock","close","apply_change","rename_account","archive_account","reactivate_account","delete_account","correct_opening","reassign_currency","undo_account"].indexOf(action)>=0) loadEditor()
                if(action==="save" || action==="save_manual" || action==="cancel_manual" || action==="accept_edit" || action==="apply_change") {
                    dirty=false
                    if(pendingAction) {let next=pendingAction;pendingAction=null;guard(next)}
                }
                if(action==="rules_load" && !rulesDirty) loadRulesForm()
                if(action==="rules_save")rulesSaved()
                if(action==="rules_discard"){loadRulesForm();setRulesLeaving(false);if(pendingAction){let next=pendingAction;pendingAction=null;guard(next)}}
                if((action==="rules_apply" || action==="rules_account_apply" || action==="rules_account_undo") && !dirty) loadEditor()
                if(action==="rules_preview" && ruleValidatingAll){validateNextRule()}
                else if(action==="rules_preview"){
                    rulePreviewKey=rulePendingPreviewKey
                    if(ruleApplyAfterPreview){ruleApplyAfterPreview=false;workflow.command("rules_account_apply",{preview:s.rulePreview.operation})}
                }
                if(action==="rules_prefill") acceptPrefill()
                if((action==="create" || action==="open" || action==="unlock") && !rulesDirty) loadRulesForm()
                if(action==="create" || action==="unlock") {password.text="";confirmation.text="";unlockPassword.text=""}
                if(s.active && (action==="create" || action==="open" || action==="unlock") && (workflow.pendingStatement||"").length)
                    startStatementImport(workflow.pendingStatement,"")
                if(action==="close") {
                    settingUp=false
                    probeTimer.restart()
                    let quitNow=closingRequested
                    if(quitNow && installAfterQuit){
                        installAfterQuit=false
                        if(!workflow.updates.handOff()){
                            closingRequested=false
                            quitNow=false
                            updateStatusDialog.open()
                        }
                    }
                    if(quitNow){allowClose=true;Qt.callLater(function(){window.close();Qt.quit()})}
                    search.clear();splitModel.clear();editDate.clear();editPayee.clear();editMemo.clear();editTotal.clear();dirty=false
                }
            }
            if(success && ["history","entry_history","select_account","create_account","undo_action","redo_action","undo_edit"].indexOf(action)>=0) syncHistoryOpen()
            settleLedgerView(action,success)
            if(contextInspection==="shortcut" && ledger.visible && canCreateLedgerRule())transactionRuleAction()
            if(action==="save" || action==="save_manual" || action==="accept_edit" || (action==="undo_edit" || action==="undo_action" || action==="redo_action"))restoreEditView()
            if(success && action==="begin_manual"){editorClosed=false;Qt.callLater(function(){ledger.positionViewAtIndex(workflow.selectedRowIndex(),ListView.Contain);editPayee.forceActiveFocus()})}
        }
    }
    // Noninteractive Store package checks use only their temporary synthetic file.
    property bool packageCheck: false
    Component.onCompleted: {
        if(packageCheck) return
        workflow.restoreWindowPosition(window)
        if(!workflow.launchHeld){startupPending=!!s.startup;probeTimer.start()}
        Qt.callLater(clampLedgerColumns)
    }
    Connections {
        target: workflow.updates
        function onAnnounced() { pendingUpdateKind=workflow.updates.resultKind; showUpdateResult() }
        function onInstallPrepared() { updateAvailableDialog.close(); guard(function(){ installAfterQuit=true; requestQuit() }) }
    }
    Timer {
        interval: 1500
        repeat: true
        running: workflow.updates.available && !updateCheckStarted
        onTriggered: {
            if(workflow.busy || startupPending || settingUp || !!s.unlockRequired) return
            updateCheckStarted=true
            workflow.updates.checkAutomatically()
        }
    }
    Timer {
        interval: 400
        repeat: true
        running: pendingUpdateKind!==""
        onTriggered: showUpdateResult()
    }
    Connections {
        target:workflow
        function onChanged() {Qt.callLater(window.clampLedgerColumns)}
        function onLaunchSettled() {if(s.active || settingUp)return;startupPending=!!s.startup;probeTimer.restart()}
        function onExternalDocument() {if(s.active || workflow.busy)return;settingUp=false;location.text=s.path;startupPending=true;probeTimer.restart()}
        function onExternalStatement() {if(!s.active)return;const path=workflow.pendingStatement;Qt.callLater(function(){startStatementImport(path,"")})}
        function onStatementNoticeChanged() {if((workflow.statementNotice||"").length)workspaceFeedback=workflow.statementNotice}
    }
    Timer {
        id:probeTimer;interval:startupPending?0:350
        onTriggered: {
            if(s.active || settingUp)return
            if(workflow.busy || openDialog.visible){restart();return}
            workflow.command(startupPending?"open":"probe",{path:location.text,promptForPassword:startupPending})
        }
    }
    function openDataset() {
        if(workflow.busy || s.path!==location.text)return
        workflow.command(s.unlockRequired?"unlock":"open",{path:location.text,password:unlockPassword.text})
    }
    property bool setupDateOverridden: false
    function suggestSetupDate() {
        if(setupDateOverridden)return
        setupDate.setFormat(workflow.suggestedDateFormat(currency.currentText))
    }
    function createDataset(overwrite) {
        location.text=workflow.datasetFilename(location.text)
        workflow.command("create",{path:location.text,name:accountName.text,currency:currency.currentText,protected:protection.checked,password:password.text,confirmation:confirmation.text,overwrite:overwrite,dateFormat:setupDate.format,defaultCategories:defaultCategories.checked})
    }
    HelpDialog {
        helpTarget: "help:create-open-file#choose-a-name-and-place"
        id:overwriteDialog;objectName:"overwriteDatasetDialog";width:Math.min(600,window.width-64);title:"Overwrite dataset?";modal:true;anchors.centerIn:parent
        standardButtons:Dialog.Cancel
        Label {text:location.text+" already exists";textFormat:Text.PlainText;wrapMode:Text.Wrap;width:Math.min(560,window.width-100)}
        footer:DialogButtonBox {
            Button {text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole}
            Button {text:"Overwrite";objectName:"confirmOverwriteDataset";DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole}
            onRejected:overwriteDialog.close()
            onAccepted:{overwriteDialog.close();createDataset(true)}
        }
    }
    ListModel {id:splitModel}
    ListModel {id:ruleModel}
    FileDialog {
        id:openDialog;objectName:"openDatasetDialog";title:"Open iSpentIt file";currentFolder:workflow.documentsFolder
        onAccepted: {
            probeTimer.stop()
            settingUp=false
            location.text=workflow.localPath(selectedFile)
            unlockPassword.clear()
            workflow.command("open",{path:location.text,promptForPassword:true})
        }
    }
    FileDialog { id:createDialog; fileMode:FileDialog.SaveFile; title:"New iSpentIt dataset";currentFolder:workflow.documentsFolder;selectedFile:workflow.suggestedFile;defaultSuffix:"ispentit";options:FileDialog.DontConfirmOverwrite
        onAccepted:location.text=workflow.datasetFilename(workflow.localPath(selectedFile))
    }
    component ActivitySpinner: BusyIndicator {
        id:spinner
        visible:running
        implicitWidth:36;implicitHeight:36;padding:0
        Accessible.name:"Working";Accessible.role:Accessible.Indicator
        contentItem:Canvas {
            id:activityArc
            property color arcColor:theme.focus
            property color trackColor:theme.divider
            onArcColorChanged:requestPaint()
            onTrackColorChanged:requestPaint()
            onPaint:{
                let ctx=getContext("2d")
                ctx.reset();ctx.lineWidth=5;ctx.lineCap="round"
                let radius=Math.min(width,height)/2-3
                ctx.beginPath();ctx.strokeStyle=trackColor
                ctx.arc(width/2,height/2,radius,0,2*Math.PI);ctx.stroke()
                ctx.beginPath();ctx.strokeStyle=arcColor
                ctx.arc(width/2,height/2,radius,-Math.PI/2,Math.PI);ctx.stroke()
            }
            // Render-thread rotation keeps the painted arc moving without
            // a JavaScript repaint for each animation frame.
            RotationAnimator on rotation {
                from:0;to:360;duration:850;loops:Animation.Infinite
                running:spinner.running && spinner.visible
            }
        }
    }
    Dialog {
        id:shutdownProgress;objectName:"shutdownProgressDialog"
        title:"Closing iSpentIt…"
        modal:true;focus:true;closePolicy:Popup.NoAutoClose;anchors.centerIn:parent
        visible:closingRequested
        width:Math.min(window.width-48,380)
        standardButtons:Dialog.NoButton
        contentItem:RowLayout {
            spacing:16
            ActivitySpinner {
                objectName:"shutdownActivityIndicator"
                running:shutdownProgress.visible
                Layout.alignment:Qt.AlignVCenter
            }
            Label {
                objectName:"shutdownProgressMessage"
                text:workflow.phase || "Closing file…"
                textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true
                Accessible.name:text
            }
        }
    }
    // Keep submitted choices alive while a separate modal owns processing.
    property string importProgressAction: ""
    function submitImportOperation(action, args) {
        if(workflow.busy || importProgressAction.length)return
        if(action === "map_import")importMapping.retainChoices=true
        importProgressAction=action
        importCategories.close()
        workflow.command(action,args)
    }
    Dialog {
        id:importProgress;objectName:"importProgressDialog"
        title:importProgressAction === "map_import" ? "Importing transactions…" : "Applying imported categories…"
        modal:true;closePolicy:Popup.NoAutoClose;anchors.centerIn:parent
        visible:importProgressAction.length>0
        width:Math.min(window.width-48,380)
        contentItem:ColumnLayout {
            Label {text:workflow.cancellationRequested?"Cancelling…":workflow.canCancel?"Please wait…":"Finishing…";Layout.fillWidth:true;wrapMode:Text.Wrap;Accessible.name:text}
            Button {objectName:"cancelImportProgress";text:workflow.cancellationRequested?"Cancelling…":"Cancel";visible:workflow.canCancel || workflow.cancellationRequested;enabled:workflow.canCancel && !workflow.cancellationRequested;Layout.alignment:Qt.AlignRight;onClicked:workflow.requestCancel()}
        }
    }
    ListModel {id:importCategoryModel}
    function showImportCategories(source) {
        let pending=s.importCategoryDecisions||[]
        const decision=source?pending.find(item=>item.source===source):pending[0]
        if(!decision)return
        importCategories.source=decision.source
        allImportCategories.checked=true
        importCategoryModel.clear()
        for(let name of decision.names)importCategoryModel.append({categoryName:name,selected:true})
        importCategories.open()
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#choose-which-categories-to-keep"
        id:importCategories;objectName:"importCategories";title:"These imported categories don’t exist yet."
        modal:true;anchors.centerIn:parent;width:Math.min(window.width-40,640);height:Math.min(window.height-40,500)
        closePolicy:workflow.busy?Popup.NoAutoClose:Popup.CloseOnEscape
        property string source:""
        ColumnLayout {
            anchors.fill:parent
            Label {text:"Select the categories to create. Unselected categories will use Uncategorized.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            CheckBox {id:allImportCategories;objectName:"allImportCategories";text:"All / None";checked:true;enabled:!workflow.busy
                onClicked:{for(let i=0;i<importCategoryModel.count;i++)importCategoryModel.setProperty(i,"selected",checked)}
            }
            ListView {
                Layout.fillWidth:true;Layout.fillHeight:true;clip:true;model:importCategoryModel
                ScrollBar.vertical:ScrollBar {policy:ScrollBar.AlwaysOn}
                delegate:CheckBox {required property string categoryName;required property bool selected;required property int index
                    width:ListView.view.width;text:categoryName;checked:selected;enabled:!workflow.busy
                    onClicked:importCategoryModel.setProperty(index,"selected",checked)
                }
            }
            RowLayout {
                Button {objectName:"applyImportCategories";text:"Apply Selected";enabled:!workflow.busy;onClicked:{let names=[];for(let i=0;i<importCategoryModel.count;i++)if(importCategoryModel.get(i).selected)names.push(importCategoryModel.get(i).categoryName);submitImportOperation("resolve_import_categories",{source:importCategories.source,selected:names})}}
                Button {objectName:"uncategorizedImport";text:"Use Uncategorized";enabled:!workflow.busy;onClicked:submitImportOperation("resolve_import_categories",{source:importCategories.source,selected:[]})}
                Button {text:"Close";enabled:!workflow.busy;onClicked:importCategories.close()}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#match-the-accounts"
        id:importMapping;objectName:"importAccountMapping";title:"Choose accounts for this import";modal:true;closePolicy:Popup.NoAutoClose
        anchors.centerIn:parent;width:Math.min(window.width-40,800);height:Math.min(window.height-40,620)
        visible:(s.importPlan||[]).length>0 && importProgressAction!=="map_import"
        property bool retainChoices:false
        property var mappings:[]
        property var choices:[]
        onOpened:{
            if(retainChoices){retainChoices=false;return}
            let options=[{id:"",label:"Choose an account"},{id:"new",label:"Create a new account"}]
            for(let a of (s.accounts||[])) options.push({id:a.id,label:a.name+" · "+a.currency+" · #"+a.id})
            choices=options
            mappings=(s.importPlan||[]).map(function(a){return {source:a.source,account:"",create:false,currency:a.currency,date:a.openingDate,useReportedOpening:false}})
        }
        function update(index,key,value){let rows=mappings.slice();let row=Object.assign({},rows[index]);row[key]=value;rows[index]=row;mappings=rows}
        contentItem:ColumnLayout {
            Label {text:"Choose an existing account or create one for each account found in the import data.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ListView {
                id:mappingList;objectName:"sourceAccountMappingList";Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:0;model:s.importPlan||[]
                delegate:ColumnLayout {
                    required property var modelData;required property int index
                    id:mappingDelegate; width:mappingList.width; spacing:0
                    TextMetrics {id:accountLineSize;font:accountHeading.font;text:"Ag"}
                    Item {
                        objectName:"sourceAccountDivider_"+index
                        visible:index>0
                        readonly property int lineHeight:Math.max(0,Math.round(accountLineSize.height))
                        readonly property int accountDividerGap:Math.max(1,Math.ceil(lineHeight/2))
                        Layout.fillWidth:true
                        Layout.preferredHeight:visible?accountDividerGap+1+accountDividerGap:0
                        Rectangle {anchors.left:parent.left;anchors.right:parent.right;y:parent.accountDividerGap;height:1;color:theme.border}
                    }
                    ColumnLayout {
                        Layout.fillWidth:true
                        Label {id:accountHeading;text:modelData.name+" · "+modelData.type+(modelData.warning?"\n"+modelData.warning:"")+" · reported balance: "+modelData.reported;textFormat:Text.PlainText;Layout.fillWidth:true;wrapMode:Text.Wrap}
                        UsableComboBox {objectName:"sourceAccountChoice_"+index;model:importMapping.choices;textRole:"label";currentIndex:importMapping.choices.findIndex(function(c){return c.id===(importMapping.mappings[mappingDelegate.index]||{}).account});Layout.fillWidth:true;Accessible.name:"Destination for "+modelData.name
                            onActivated:function(choiceIndex){let item=importMapping.choices[choiceIndex];importMapping.update(mappingDelegate.index,"account",item.id);importMapping.update(mappingDelegate.index,"create",item.id==="new")}}
                        RowLayout {
                            visible:!!importMapping.mappings[index] && importMapping.mappings[index].create
                            Label {text:"Currency"}
                            UsableComboBox {objectName:"sourceCurrency_"+index;model:workflow.currencies;currentIndex:workflow.currencies.indexOf((importMapping.mappings[mappingDelegate.index]||{}).currency);Accessible.name:"Currency for "+modelData.name;onActivated:function(choiceIndex){importMapping.update(mappingDelegate.index,"currency",currentText)}}
                            Label {text:"Opening date"}
                            NavigableTextField {id:sourceOpeningDate;objectName:"sourceOpeningDate_"+index;Layout.fillWidth:true;text:importMapping.mappings[index]?importMapping.mappings[index].date:"";placeholderText:s.dateFormat||"YYYY-MM-DD";Accessible.name:"Opening date for "+modelData.name;onTextEdited:importMapping.update(mappingDelegate.index,"date",text)}
                            CalendarPicker {objectName:"sourceOpeningCalendar_"+index;workflow:window.workflowBackend;field:sourceOpeningDate;onSelected:function(value){importMapping.update(mappingDelegate.index,"date",value)}}
                        }
                        RowLayout {
                            visible:!!importMapping.mappings[index] && importMapping.mappings[index].create
                            Label {text:"Opening balance"}
                            UsableComboBox {objectName:"sourceOpeningBalance_"+index;Layout.fillWidth:true;Accessible.name:"Opening balance for "+modelData.name
                                model:modelData.offerReportedOpening?["0.00","Use reported balance as opening: "+modelData.reported]:["0.00"]
                                currentIndex:(importMapping.mappings[mappingDelegate.index]||{}).useReportedOpening?1:0
                                onActivated:function(choiceIndex){importMapping.update(mappingDelegate.index,"useReportedOpening",choiceIndex===1)}
                            }
                        }
                    }
                }
            }
            RowLayout {
                Button {objectName:"confirmImportMappings";text:"Import";enabled:!workflow.busy && importMapping.mappings.length>0 && importMapping.mappings.every(function(a){return a.account!==""});onClicked:submitImportOperation("map_import",{mappings:importMapping.mappings})}
                Button {text:"Cancel";enabled:!workflow.busy;onClicked:workflow.command("cancel_import_mapping")}
            }
            Label {text:errorDialog===importMapping?workflow.error:"";visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true;textFormat:Text.PlainText}
        }
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#if-the-dates-could-mean-two-things"
        id:importDateOrder;objectName:"importDateOrderDialog";title:"Which date order does this file use?"
        modal:true;closePolicy:Popup.NoAutoClose;anchors.centerIn:parent
        width:Math.min(window.width-48,560)
        visible:!!(s.importDateQuestion||{}).example
        property string choice:""
        onVisibleChanged:if(visible)choice=""
        ColumnLayout {
            anchors.fill:parent
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:"We couldn’t determine the date order from this file. For example, " + ((s.importDateQuestion||{}).example||"") + " could mean either:"}
            RadioButton {objectName:"importDateDMY";text:"Day / Month / Year — "+((s.importDateQuestion||{}).dmy||"");checked:importDateOrder.choice==="DMY";onClicked:importDateOrder.choice="DMY"}
            RadioButton {objectName:"importDateMDY";text:"Month / Day / Year — "+((s.importDateQuestion||{}).mdy||"");checked:importDateOrder.choice==="MDY";onClicked:importDateOrder.choice="MDY"}
            RowLayout {
                Button {objectName:"confirmImportDate";text:"Continue";enabled:!workflow.busy && importDateOrder.choice!=="";onClicked:workflow.command("confirm_import_date",{profile:importDateOrder.choice})}
                Button {text:"Cancel import";enabled:!workflow.busy;onClicked:workflow.command("cancel_import_date")}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#match-the-accounts"
        id:importDestinationDialog;objectName:"importDestinationDialog";title:"Choose import destination";modal:true;closePolicy:Popup.NoAutoClose;anchors.centerIn:parent
        visible:!!s.importDestination
        standardButtons:Dialog.Ok|Dialog.Cancel
        contentItem:UsableComboBox {id:importDestinationAccount;objectName:"importDestinationAccount";model:s.accounts||[];textRole:"name";Accessible.name:"Import destination account"}
        onAccepted:workflow.command("confirm_import_destination",{account:importDestinationAccount.currentIndex>=0?importDestinationAccount.model[importDestinationAccount.currentIndex].id:""})
        onRejected:workflow.command("cancel_import_destination")
    }
    property string importTarget: ""
    function externalPath(value) {
        if(typeof value==="string" && !value.startsWith("file:"))return value
        return workflow.localPath(value)
    }
    function accountIsArchived(id) { return (s.archivedAccounts||[]).some(function(account){return account.id===id}) }
    function statementImportOpen() { return importDialog.visible || importDestinationDialog.visible || importDateOrder.visible || importMapping.visible }
    function acceptStatementDrop(drop, accountId) {
        if(!drop.hasUrls)return
        requestExternalFiles(drop.urls, accountId||"")
        drop.acceptProposedAction()
    }
    function startStatementImport(path, accountId) {
        if(!path)return
        if(!s.active){if(!workflow.holdStatement(path))workflow.refuseStatement("several");return}
        if(workflow.busy || statementImportOpen() || pendingAction){workflow.clearPendingStatement();workflow.refuseStatement(workflow.busy || pendingAction?"busy":"several");return}
        if(accountId && accountIsArchived(accountId)){workflow.clearPendingStatement();workflow.refuseStatement("archived");return}
        workflow.clearPendingStatement()
        workflow.setStatementNotice("")
        guard(function(){importTarget=accountId||"";workflow.command("import",{path:path,account:importTarget})})
    }
    function requestExternalFiles(urls, accountId) {
        if(!urls || urls.length===0)return
        let paths=[]
        for(let i=0;i<urls.length;++i)paths.push(externalPath(urls[i]))
        if(paths.length>1){
            let statement=false, documents=true
            for(const path of paths){const kind=workflow.launchFileKind(path);if(kind==="statement")statement=true;if(kind!=="document")documents=false}
            if(!statement && documents)workflow.setStatementNotice("Open one iSpentIt file at a time.")
            else workflow.refuseStatement("several")
            return
        }
        const path=paths[0]
        const kind=workflow.launchFileKind(path)
        if(kind==="document"){workflow.acceptExternalDocument(path);return}
        if(kind!=="statement"){workflow.refuseStatement("type");return}
        startStatementImport(path, accountId||"")
    }
    FileDialog { id:importDialog; title:"Import statement"; nameFilters:["Statement files (*.qif *.ofx *.qfx *.qbo *.aso)","QIF files (*.qif)","OFX files (*.ofx)","QFX files (*.qfx)","QBO files (*.qbo)","ASO files (*.aso)","All files (*)"]; onAccepted:workflow.command("import",{path:workflow.localPath(selectedFile),account:importTarget}) }
    property var qifExportRows: []
    property var exchangeData: ({})
    property var exchangeSelections: ({rules:[],reports:[],categories:[]})
    property var exchangeCategoryMappings: ({})
    property var exchangeAccountMappings: ({})
    property var exchangeIncomeChoices: ({})
    property string exchangeFailure: ""
    property string exchangeSaveKind: ""
    property var exchangeSaveArgs: ({})
    readonly property bool fileExchangeEnabled: !!s.active && !workflow.busy && !s.actionPreparing && !rulesLeaving && !reportsWorkspace.leaving
    function updateQifRow(index,key,value) {
        if(key==="start" || key==="end"){qifExportRows[index][key]=value;return}
        let rows=qifExportRows.slice();rows[index]=Object.assign({},rows[index]);rows[index][key]=value;qifExportRows=rows
    }
    function toggleExchange(section,index,checked) {
        let selections=Object.assign({},exchangeSelections),values=(selections[section]||[]).slice()
        if(checked && values.indexOf(index)<0)values.push(index)
        if(!checked)values=values.filter(i=>i!==index)
        selections[section]=values;exchangeSelections=selections
    }
    function allExchange(section,checked) {
        let selections=Object.assign({},exchangeSelections);selections[section]=checked?(exchangeData[section]||[]).map(r=>r.index):[];exchangeSelections=selections
    }
    function exchangeMapping(account,key,value) {
        let map=Object.assign({},account?exchangeAccountMappings:exchangeCategoryMappings);map[key]=value
        if(account)exchangeAccountMappings=map;else exchangeCategoryMappings=map
    }
    function prepareDefinitionImport() {
        exchangeData=s.exchangePreview||{}
        let selections={};for(let section of ["rules","reports","categories"])selections[section]=(exchangeData[section]||[]).map(r=>r.index)
        exchangeSelections=selections;exchangeIncomeChoices={};exchangeCategoryMappings={};exchangeAccountMappings={}
        for(let r of exchangeData.categoryReferences||[])exchangeMapping(false,r.key,r.target)
        for(let r of exchangeData.accountReferences||[])exchangeMapping(true,r.key,r.target)
        definitionImportDialog.open()
    }
    function chooseExport(kind,args) {
        exchangeFailure="";exchangeSaveKind=kind;exchangeSaveArgs=args
        exchangeSaveDialog.nameFilters=kind==="qif"?["QIF files (*.qif)"]:["iSpentIt exports (*.ispentit.json)"]
        exchangeSaveDialog.defaultSuffix=kind==="qif"?"qif":"ispentit.json"
        exchangeSaveDialog.open()
    }
    FileDialog {
        id:exchangeSaveDialog;objectName:"exchangeSaveDialog";fileMode:FileDialog.SaveFile;title:"Save export";acceptLabel:"Save";currentFolder:workflow.documentsFolder
        onAccepted:{let args=Object.assign({},exchangeSaveArgs);args.path=workflow.localPath(selectedFile);workflow.command(exchangeSaveKind==="qif"?"exchange_qif_export":"exchange_export",args)}
    }
    FileDialog {
        id:exchangeOpenDialog;objectName:"exchangeOpenDialog";fileMode:FileDialog.OpenFile;title:"Open iSpentIt export"
        nameFilters:["iSpentIt exports (*.ispentit.json *.spentit.json)","JSON files (*.json)"]
        onAccepted:workflow.command("exchange_read",{path:workflow.localPath(selectedFile)})
    }
    component ExchangeFeedback: RowLayout {
        required property var owner
        Layout.fillWidth:true
        visible:workflow.busy || (window.errorDialog===owner && !!window.exchangeFailure)
        ActivitySpinner {objectName:"exchangeSpinner";running:workflow.busy;Layout.alignment:Qt.AlignTop}
        Label {
            objectName:"exchangeFeedbackText"
            Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
            text:workflow.busy?(workflow.cancellationRequested?"Cancelling…":(workflow.phase||"Please wait…")):(window.errorDialog===owner?window.exchangeFailure:"")
            color:workflow.busy?theme.text:theme.error
            Accessible.name:text
        }
    }
    Dialog {
        id:qifExportDialog;closePolicy:workflow.busy?Popup.NoAutoClose:Popup.CloseOnEscape;objectName:"qifExportDialog";title:"QIF Export";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,820);height:Math.min(window.height-80,650)
        ColumnLayout {
            anchors.fill:parent
            Label {text:"Select accounts and inclusive date ranges.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ScrollView {
                Layout.fillWidth:true;Layout.fillHeight:true;clip:true;contentWidth:availableWidth
                ColumnLayout {
                    width:parent.width
                    Repeater {
                        model:window.qifExportRows
                        delegate:ColumnLayout {
                            required property var modelData;required property int index
                            Layout.fillWidth:true
                            CheckBox {objectName:"qifAccount_"+index;text:modelData.name+" ("+modelData.currency+")";checked:modelData.checked;onClicked:window.updateQifRow(index,"checked",checked)}
                            RowLayout {
                                Layout.fillWidth:true;Layout.leftMargin:28
                                Label {text:"From"}
                                TextField {id:qifFrom;objectName:"qifFrom_"+index;text:modelData.start;Layout.fillWidth:true;Accessible.name:"Start date for "+modelData.name;onTextEdited:window.updateQifRow(index,"start",text)}
                                CalendarPicker {workflow:window.workflowBackend;field:qifFrom;onSelected:function(value){qifFrom.text=value;window.updateQifRow(index,"start",value)}}
                                Label {text:"To"}
                                TextField {id:qifTo;objectName:"qifTo_"+index;text:modelData.end;Layout.fillWidth:true;Accessible.name:"End date for "+modelData.name;onTextEdited:window.updateQifRow(index,"end",text)}
                                CalendarPicker {workflow:window.workflowBackend;field:qifTo;onSelected:function(value){qifTo.text=value;window.updateQifRow(index,"end",value)}}
                            }
                        }
                    }
                }
            }
            CheckBox {id:qifCategories;objectName:"qifIncludeCategories";text:"Include categories";checked:true}
            CheckBox {id:qifOpening;objectName:"qifIncludeOpening";text:"Include opening balance";checked:true}
            Label {text:"Transfer references are included. Exports are unencrypted text files.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ExchangeFeedback {objectName:"qifExportFeedback";owner:qifExportDialog}
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {text:"Cancel";onClicked:{if(workflow.busy)workflow.requestCancel();else qifExportDialog.close()}}
                Button {objectName:"qifExportSave";text:"Export…";enabled:!workflow.busy && window.qifExportRows.some(r=>r.checked);onClicked:window.chooseExport("qif",{accounts:window.qifExportRows.filter(r=>r.checked),categories:qifCategories.checked,opening:qifOpening.checked})}
            }
        }
    }
    Dialog {
        id:definitionExportDialog;closePolicy:workflow.busy?Popup.NoAutoClose:Popup.CloseOnEscape;objectName:"definitionExportDialog";title:"iSpentIt Export";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,480)
        onOpened:{exchangeFailure="";exportRules.checked=true;exportReports.checked=true;exportCategories.checked=true}
        ColumnLayout {
            anchors.fill:parent
            CheckBox {id:exportRules;objectName:"exportRules";text:"Rules";enabled:!!s.rulesSupported;checked:true}
            CheckBox {id:exportReports;objectName:"exportReports";text:"Reports";checked:true}
            CheckBox {id:exportCategories;objectName:"exportCategories";text:"Categories";checked:true}
            Label {text:"Export saved definitions as an unencrypted text file.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ExchangeFeedback {objectName:"definitionExportFeedback";owner:definitionExportDialog}
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {text:"Cancel";onClicked:{if(workflow.busy)workflow.requestCancel();else definitionExportDialog.close()}}
                Button {objectName:"definitionExportSave";text:"Export…";enabled:!workflow.busy && ((exportRules.enabled && exportRules.checked)||exportReports.checked||exportCategories.checked);onClicked:window.chooseExport("definitions",{rules:exportRules.enabled && exportRules.checked,reports:exportReports.checked,categories:exportCategories.checked})}
            }
        }
    }
    component ExchangeSection: ColumnLayout {
        required property string section
        required property string heading
        readonly property var items:window.exchangeData[section]||[]
        visible:items.length>0;Layout.fillWidth:true
        RowLayout {
            Label {text:heading;font.bold:true;Layout.fillWidth:true}
            CheckBox {text:"All";tristate:true;checkState:(window.exchangeSelections[section]||[]).length===0?Qt.Unchecked:(window.exchangeSelections[section]||[]).length===items.length?Qt.Checked:Qt.PartiallyChecked;nextCheckState:function(){return checkState===Qt.Checked?Qt.Unchecked:Qt.Checked};onClicked:window.allExchange(section,checkState===Qt.Checked)}
        }
        Repeater {
            model:items
            delegate:ColumnLayout {
                required property var modelData
                Layout.fillWidth:true
                CheckBox {objectName:"import_"+section+"_"+modelData.index;text:modelData.name;checked:(window.exchangeSelections[section]||[]).indexOf(modelData.index)>=0;onClicked:window.toggleExchange(section,modelData.index,checked)}
                RowLayout {
                    visible:section==="categories" && !!modelData.incomeConflict && (window.exchangeSelections.categories||[]).indexOf(modelData.index)>=0
                    Layout.leftMargin:28;Layout.fillWidth:true
                    Label {text:"Income setting differs:"}
                    ComboBox {
                        Layout.fillWidth:true;model:["Choose…","Keep existing ("+(modelData.existingIncome?"Income":"Expense")+")","Use imported ("+(modelData.incomingIncome?"Income":"Expense")+")"]
                        onActivated:{let choices=Object.assign({},window.exchangeIncomeChoices);choices[modelData.index]=currentIndex;window.exchangeIncomeChoices=choices}
                    }
                }
            }
        }
    }
    Dialog {
        id:definitionImportDialog;closePolicy:workflow.busy?Popup.NoAutoClose:Popup.CloseOnEscape;objectName:"definitionImportDialog";title:"iSpentIt Import";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,760);height:Math.min(window.height-80,740)
        ColumnLayout {
            anchors.fill:parent
            ScrollView {
                Layout.fillWidth:true;Layout.fillHeight:true;contentWidth:availableWidth;clip:true
                ColumnLayout {
                    width:parent.width
                    ExchangeSection {section:"rules";heading:"Rules"}
                    ExchangeSection {section:"reports";heading:"Reports"}
                    ExchangeSection {section:"categories";heading:"Categories"}
                    Label {visible:!(window.exchangeData.rules||[]).length && !(window.exchangeData.reports||[]).length && !(window.exchangeData.categories||[]).length;text:"This file contains no definitions."}
                    CheckBox {id:showExchangeMappings;text:"Account and category mapping";checked:true;visible:(window.exchangeData.accountReferences||[]).length>0 || (window.exchangeData.categoryReferences||[]).length>0}
                    ColumnLayout {
                        visible:showExchangeMappings.checked;Layout.fillWidth:true
                        Label {text:"Mappings are needed only for the rules and reports you select. Select missing categories above to create them, or choose an existing category below.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Repeater {
                            model:window.exchangeData.accountReferences||[]
                            delegate:ColumnLayout {
                                required property var modelData
                                Layout.fillWidth:true
                                Label {text:"Account: "+modelData.name;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
                                ComboBox {
                                    Layout.fillWidth:true;textRole:"name";valueRole:"id"
                                    model:(window.exchangeData.accountTargets||[]).filter(a=>!a.id || a.currency===modelData.currency)
                                    currentIndex:Math.max(0,model.findIndex(a=>a.id===(window.exchangeAccountMappings[modelData.key]||"")))
                                    onActivated:window.exchangeMapping(true,modelData.key,currentValue)
                                }
                            }
                        }
                        Repeater {
                            model:window.exchangeData.categoryReferences||[]
                            delegate:ColumnLayout {
                                required property var modelData
                                Layout.fillWidth:true
                                Label {text:"Category: "+modelData.name;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
                                ComboBox {
                                    Layout.fillWidth:true;textRole:"name";valueRole:"id";model:window.exchangeData.categoryTargets||[]
                                    currentIndex:Math.max(0,model.findIndex(c=>c.id===(window.exchangeCategoryMappings[modelData.key]||"")))
                                    onActivated:window.exchangeMapping(false,modelData.key,currentValue)
                                }
                            }
                        }
                    }
                }
            }
            Label {text:"Rules and reports are added as new definitions. Rules are not applied to transactions.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ExchangeFeedback {objectName:"definitionImportFeedback";owner:definitionImportDialog}
            RowLayout {
                Layout.alignment:Qt.AlignRight
                Button {text:"Cancel";onClicked:{if(workflow.busy)workflow.requestCancel();else definitionImportDialog.close()}}
                Button {objectName:"definitionImportSave";text:"Import";enabled:!workflow.busy && (window.exchangeSelections.rules.length+window.exchangeSelections.reports.length+window.exchangeSelections.categories.length)>0;onClicked:{let args=Object.assign({},window.exchangeSelections);args.categoryMappings=window.exchangeCategoryMappings;args.accountMappings=window.exchangeAccountMappings;args.incomeChoices=window.exchangeIncomeChoices;workflow.command("exchange_import",args)}}
            }
        }
    }
    Dialog {
        id:exchangeResultDialog;objectName:"exchangeResultDialog";title:"File saved";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,420);standardButtons:Dialog.Ok
        Label {text:s.exchangeMessage||"";textFormat:Text.PlainText}
    }

    HelpDialog {
        helpTarget: "help:add-correct-transactions#divide-a-purchase-into-splits"
        id:splitMismatch;objectName:"splitMismatchDialog";title:"Change transaction amount?";modal:true;anchors.centerIn:parent
        onRejected:pendingAction=null
        ColumnLayout {
            Label {textFormat:Text.PlainText;text:"The splits add up to "+splitSum+". Change the transaction amount from "+editTotal.text+" to "+splitSum+"?";wrapMode:Text.Wrap;Layout.maximumWidth:480}
            RowLayout {
                Button {objectName:"splitChangeAmount";text:"Change amount";onClicked:{editTotal.text=splitSum;dirty=true;splitMismatch.close();saveEditor()}}
                Button {objectName:"splitKeepEditing";text:"Keep editing";onClicked:{pendingAction=null;splitMismatch.close()}}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:add-correct-transactions#correct-an-entry"
        id:unsaved;objectName:"unsavedDialog"; title:"Unsaved changes"; modal:true; anchors.centerIn:parent
        ColumnLayout {
            Label {textFormat:Text.PlainText;text:"Save your changes before leaving?"}
            RowLayout {
                Button {objectName:"guardSave";text:"Save";onClicked:{let next=pendingAction;dismiss(unsaved);pendingAction=next;if(!prepareSplitAmounts() && splitSum!=="")splitMismatch.open();else saveEditor()}}
                Button {objectName:"guardDiscard";text:"Discard";onClicked:{let next=pendingAction;pendingAction=null;dismiss(unsaved);discardEditor(next)}}
                Button {objectName:"guardStay";text:"Stay";onClicked:{unsaved.close();pendingAction=null}}
            }
        }
        onRejected:if(!guardHandoff){pendingAction=null}
    }
    HelpDialog {
        helpTarget: "help:add-correct-transactions#correct-an-entry"
        id:changePreview;objectName:"committedChangePreview";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,820);height:Math.min(window.height-80,650)
        title:(s.changePreview||{}).title||"Review change"
        onRejected:if(!guardHandoff){pendingAction=null;workflow.command("cancel_change")}
        ColumnLayout {
            anchors.fill:parent
            Label {objectName:"changeBalanceImpact";textFormat:Text.PlainText;text:(s.changePreview||{}).balanceImpact||"";font.bold:true;wrapMode:Text.Wrap;Layout.fillWidth:true}
            UsableScrollView {
                id:previewScroll;Layout.fillWidth:true;Layout.fillHeight:true;contentWidth:availableWidth
                ColumnLayout {
                    width:previewScroll.availableWidth
                    Repeater {
                        model:(s.changePreview||{}).snapshots||[]
                        ColumnLayout {
                            required property var modelData
                            Layout.fillWidth:true
                            Label {textFormat:Text.PlainText;text:modelData.label;font.bold:true}
                            Label {textFormat:Text.PlainText;text:modelData.summary;wrapMode:Text.Wrap;Layout.fillWidth:true}
                            ListView {
                                id:previewAllocations;model:modelData.splits;clip:true;reuseItems:true
                                Layout.fillWidth:true;Layout.preferredHeight:Math.min(150,contentHeight)
                                ScrollBar.vertical:UsableScrollBar {}
                                delegate:Label {required property var modelData;width:previewAllocations.width;textFormat:Text.PlainText;text:modelData.category+" · "+modelData.memo+" · "+modelData.amount;wrapMode:Text.Wrap}
                            }
                        }
                    }
                }
            }
            Label {textFormat:Text.PlainText;text:errorDialog===changePreview?workflow.error:"";visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Button {objectName:"applyCommittedChange";text:(s.changePreview||{}).applyLabel||"Apply";enabled:!workflow.busy && !!(s.changePreview||{}).id;onClicked:workflow.command("apply_change",{preview:s.changePreview.id})}
                Button {objectName:"cancelCommittedChange";text:"Cancel";enabled:!workflow.busy;onClicked:{changePreview.close();pendingAction=null;workflow.command("cancel_change")}}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#if-ispentit-created-the-other-side"
        id:mergePreview;objectName:"mergePreview";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,720)
        title:"Link transactions"
        onRejected:if(!guardHandoff)workflow.command("cancel_merge")
        ColumnLayout {
            anchors.fill:parent
            Label {objectName:"mergePreviewNote";textFormat:Text.PlainText;text:(s.transferMergePreview||{}).note||"";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {objectName:"mergePreviewImpact";textFormat:Text.PlainText;text:(s.transferMergePreview||{}).balanceImpact||"";font.bold:true;wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {textFormat:Text.PlainText;text:"Removes the duplicate transfer created by iSpentIt. The transaction in the other account remains.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {textFormat:Text.PlainText;text:errorDialog===mergePreview?workflow.error:"";visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Button {objectName:"confirmMerge";text:"Link";enabled:!workflow.busy && !!(s.transferMergePreview||{}).id;onClicked:workflow.command("transfer_merge_apply",{preview:s.transferMergePreview.id})}
                Button {objectName:"cancelMerge";text:"Cancel";enabled:!workflow.busy;onClicked:{mergePreview.close();workflow.command("cancel_merge")}}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:add-correct-transactions"
        id:bulkDialog;objectName:"bulkDialog";title:(s.bulkPreview||{}).title||"Review changes";modal:true;anchors.centerIn:parent;width:Math.min(850,window.width-80);height:Math.min(600,window.height-80)
        ColumnLayout {
            anchors.fill:parent
            Label {text:(s.bulkPreview||{}).impact||"";textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            ListView {
                id:bulkLines;objectName:"bulkPreviewLines";model:(s.bulkPreview||{}).lines||[];clip:true;reuseItems:true;Layout.fillWidth:true;Layout.fillHeight:true
                ScrollBar.vertical:UsableScrollBar {}
                delegate:Label {required property string modelData;width:bulkLines.width;text:modelData;textFormat:Text.PlainText;wrapMode:Text.Wrap}
            }
            Label {text:errorDialog===bulkDialog?workflow.error:"";textFormat:Text.PlainText;visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Button {objectName:"applyBulk";text:"Apply all";enabled:!workflow.busy && !!(s.bulkPreview||{}).id;onClicked:workflow.command("apply_bulk",{preview:s.bulkPreview.id})}
                Button {objectName:"cancelBulk";text:"Cancel";enabled:!workflow.busy;onClicked:{bulkDialog.close();workflow.command("cancel_bulk")}}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:use-rules#preview-save-and-apply"
        id:reapplyDialog;objectName:"reapplyDialog";title:(s.reapplyPreview||{}).title||"Reapply rules";modal:true;anchors.centerIn:parent;width:Math.min(850,window.width-80);height:Math.min(600,window.height-80)
        ColumnLayout {
            anchors.fill:parent
            Label {text:(s.reapplyPreview||{}).impact||"";textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {text:((s.reapplyPreview||{}).evaluated||0)+" accepted transactions checked · "+((s.reapplyPreview||{}).changed||0)+" changed";textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            ListView {
                id:reapplyLines;objectName:"reapplyPreviewLines";model:(s.reapplyPreview||{}).lines||[];clip:true;reuseItems:true;Layout.fillWidth:true;Layout.fillHeight:true
                ScrollBar.vertical:UsableScrollBar {}
                delegate:Label {required property string modelData;width:reapplyLines.width;text:modelData;textFormat:Text.PlainText;wrapMode:Text.Wrap}
            }
            Label {text:(s.reapplyPreview||{}).omitted||"";visible:text.length>0;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {text:errorDialog===reapplyDialog?workflow.error:"";textFormat:Text.PlainText;visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Button {objectName:"applyReapply";text:"Apply";enabled:!workflow.busy && !!(s.reapplyPreview||{}).id;onClicked:workflow.command("rules_reapply_apply",{preview:s.reapplyPreview.id})}
                Button {objectName:"cancelReapply";text:"Cancel";enabled:!workflow.busy;onClicked:{reapplyDialog.close();workflow.command("cancel_reapply")}}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#is-it-a-payment-between-accounts"
        id:transferSuggestionSettings;objectName:"transferSuggestionSettings";title:"Hidden transfer matches";standardButtons:Dialog.Close;modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,700)
        contentItem:ColumnLayout {
                        Label {text:"Hide recurring suggestions that are not transfers. Transactions stay in your accounts. Remove a setting to allow those suggestions again.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Label {text:"Choose which transfer suggestions to hide.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Button {text:"Hide matches…";onClicked:openLinkExclusion({payee:"",account:s.accountId},null)}
                        Repeater {model:s.linkExclusions||[];delegate:RowLayout {
                            required property var modelData;Layout.fillWidth:true
                            Label {text:(modelData.account==="0"?"All accounts":"Account "+modelData.account)+" · "+modelData.field+" · "+(modelData.regex?"Regex: ":"Exact: ")+modelData.expression;textFormat:Text.PlainText;elide:Text.ElideRight;Layout.fillWidth:true}
                            Button {text:"Edit";onClicked:openLinkExclusion({},modelData)}
                            Button {text:"Remove…";onClicked:openLinkExclusion({},Object.assign({},modelData,{removed:true}))}
                        }}
        }
    }
    HelpDialog {
        helpTarget: "help:use-rules#transaction-and-split-rules"
        id:ruleSplitDialog;objectName:"ruleSplitDialog";title:"Create a rule for";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,600)
        standardButtons:Dialog.Cancel
        contentItem:ColumnLayout {
            Repeater {model:ruleCreateChoices()
                Button {required property var modelData;objectName:"ruleSplitChoice_"+modelData.index;text:modelData.label
                    onClicked:createRuleTarget(modelData.index)}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:use-rules#keep-and-change-your-rules"
        id:matchedRuleDialog;objectName:"matchedRuleDialog";title:"Choose a rule to edit";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,640)
        ColumnLayout {
            width:matchedRuleDialog.availableWidth
            Repeater {
                model:ruleChoices()
                Button {required property var modelData;objectName:"matchedRule_"+modelData.rule;text:modelData.label;onClicked:editMatched(modelData.rule)}
            }
        }
    }
    Menu {
        id:categoryContext;objectName:"categoryContextMenu"
        LedgerMenuItem {objectName:"renameCategory";text:"Rename";enabled:!categoryMenuEntry.account && !categoryMenuEntry.deleted;onTriggered:categoryMenuAction("rename")}
        LedgerMenuItem {objectName:"archiveCategory";text:categoryMenuEntry.ownArchived?"Unarchive":"Archive";enabled:!categoryMenuEntry.account && !categoryMenuEntry.deleted;onTriggered:categoryMenuAction(categoryMenuEntry.ownArchived?"unarchive":"archive")}
        LedgerMenuItem {objectName:"deleteCategory";text:"Delete unused category";enabled:!categoryMenuEntry.account && !categoryMenuEntry.deleted;onTriggered:categoryMenuAction("delete")}
    }
    HelpDialog {
        helpTarget: "help:organize-categories#choose-a-category-for-a-transaction"
        id:categoryPicker;objectName:"categoryPicker";onOpened:pickerFeedback="";title:"Choose split category";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,700);height:Math.min(window.height-80,650)
        ColumnLayout {
            anchors.fill:parent
            Label {textFormat:Text.PlainText;text:pickerIndex>=0 && pickerIndex<splitModel.count?"Current: "+splitModel.get(pickerIndex).categoryDisplay:"";wrapMode:Text.Wrap;Layout.fillWidth:true}
            ClearableSearchField {id:categorySearch;onClearRequested:clearSearch();objectName:"categoryPickerSearch";placeholderText:"Search categories";Layout.fillWidth:true;maximumLength:256;Accessible.name:"Category search";onAccepted:{let account=accountForName(categorySearch.text);if(account){chooseCategory("",categorySearch.text);return}let match=(s.categories||[]).find(function(c){return c.assignable && workflow.categoryNameMatches(c.path,categorySearch.text)});if(match)chooseCategory(match.id,match.path)}}
            ListView {
                id:pickerChoices;Layout.fillWidth:true;Layout.fillHeight:true;clip:true;reuseItems:true
                model:sortedCategories((s.categories||[]).concat(s.accountCategories||[]).filter(function(c){return !c.deleted && !c.archived && (c.path+" "+(c.aliases||"")).toLowerCase().indexOf(categorySearch.text.toLowerCase())>=0}))
                ScrollBar.vertical:UsableScrollBar {}
                delegate:Button {required property var modelData;width:pickerChoices.width;text:modelData.path+(modelData.account?" [Account]"+(pickerIndex===-2?" — use transfer workflow":"")+(modelData.accountId===s.accountId?" — current account":""):(modelData.group?" (group)":""));enabled:modelData.account?(pickerIndex!==-2 && modelData.accountId!==s.accountId):modelData.assignable;objectName:modelData.account?"pickAccount_"+modelData.accountId:"pickCategory_"+modelData.id;onClicked:if(modelData.account)chooseAccountDestination(modelData.accountId);else chooseCategory(modelData.id,modelData.path)}
            }
            Button {objectName:"chooseUncategorized";text:"Uncategorized";onClicked:chooseCategory("","")}
            NavigableTextField {id:unmappedCategory;objectName:"unmappedCategoryText";placeholderText:"Explicit unmapped classification text";Layout.fillWidth:true;Accessible.name:"Unmapped category text"}
            Button {objectName:"chooseUnmapped";text:"Keep as unmapped text";enabled:unmappedCategory.text.length>0;onClicked:chooseCategory("",unmappedCategory.text)}
            Label {text:pickerFeedback;visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {text:"Accounts are transfer destinations. Their aliases identify the same account. Rules cannot create transfers; use the transfer workflow.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {text:"Choose a category within a group.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Button {text:"Cancel";onClicked:categoryPicker.close()}
        }
    }
    HelpDialog {
        helpTarget: "help:set-up-accounts#rename-or-put-an-account-aside"
        id:renameDialog;onOpened:renameField.forceActiveFocus();objectName:"renameAccountDialog";title:"Rename account";modal:true;anchors.centerIn:parent;standardButtons:Dialog.Ok|Dialog.Cancel
        width:Math.min(window.width-48,480)
        ColumnLayout {
            width:renameDialog.availableWidth
            NavigableTextField {id:renameField;objectName:"renameAccountName";Layout.fillWidth:true;Accessible.name:"Account name";onAccepted:acceptDialog(renameDialog)}
            Label {text:"This changes the current display name only.";wrapMode:Text.Wrap;Layout.fillWidth:true}
        }
        onAccepted:workflow.command("rename_account",{operation:workflow.newIdentity(),name:renameField.text})
    }
    HelpDialog {
        helpTarget: "help:set-up-accounts#delete-an-unused-account"
        id:deleteAccountDialog;objectName:"deleteAccountDialog";title:"Delete empty account?";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,520)
        Label {width:deleteAccountDialog.availableWidth;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:s.accountDeletionClearsHistory?"Deleting this account will clear Undo and Redo for this file. This cannot be undone.":"Delete this empty account? This cannot be undone."}
        footer:DialogButtonBox {
            alignment:Qt.AlignRight;spacing:8
            Button {objectName:"cancelDeleteAccount";text:"Cancel";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole}
            Button {objectName:"confirmDeleteAccount";text:"Delete account";DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole}
        }
        onAccepted:workflow.command("delete_account",{operation:workflow.newIdentity(),confirmedHistory:!!s.accountDeletionClearsHistory})
    }
    HelpDialog {
        id:deleteCategoryDialog;objectName:"deleteCategoryDialog";title:"Delete category?";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,640);standardButtons:Dialog.Ok|Dialog.Cancel
        helpTarget:"help:organize-categories"
        Label {width:deleteCategoryDialog.availableWidth;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:"Deleting this category will clear Undo and Redo for this file. This cannot be undone."}
        onOpened:standardButton(Dialog.Ok).text="Delete category"
        onAccepted:workflow.command("apply_category",{preview:s.categoryPreview.id,confirmedHistory:true})
        onRejected:{categorySaving=false;workflow.command("cancel_category_preview")}
    }
    HelpDialog {
        helpTarget: "help:set-up-accounts#set-the-starting-balance"
        id:correctOpeningDialog;objectName:"correctOpeningDialog";title:"Correct opening balance";modal:true;anchors.centerIn:parent;standardButtons:Dialog.Ok|Dialog.Cancel
        width:Math.min(window.width-48,520)
        ColumnLayout {
            width:correctOpeningDialog.availableWidth
            Label {text:"Update the opening date and/or balance.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
            NavigableTextField {id:correctDate;Layout.fillWidth:true;objectName:"correctOpeningDate";placeholderText:s.dateFormat||"YYYY-MM-DD";Accessible.name:"Corrected opening date";onAccepted:acceptDialog(correctOpeningDialog)}
                CalendarPicker {objectName:"correctOpeningCalendar";workflow:window.workflowBackend;field:correctDate;onSelected:function(value){correctDate.text=value}}
            }
            NavigableTextField {id:correctAmount;onEditingFinished:if(!window.helpFocusSuspended)resolveAmount(correctAmount);objectName:"correctOpeningAmount";placeholderText:"Amount";Accessible.name:"Corrected opening amount";onAccepted:acceptDialog(correctOpeningDialog)}
        }
        onOpened: {
            correctAmount.forceActiveFocus()
            correctAmount.selectAll()
        }
        onAccepted:workflow.command("correct_opening",{operation:workflow.newIdentity(),date:correctDate.text,amount:correctAmount.text})
    }
    HelpDialog {
        helpTarget: "help:set-up-accounts#choose-the-currency"
        id:currencyDialog;objectName:"currencyDialog";title:"Change account currency";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,520);standardButtons:Dialog.NoButton
        ColumnLayout {
            width:currencyDialog.availableWidth
            Label {text:"Choose the account currency.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            Label {objectName:"currencyWarning";visible:!!s.currencyWarning;wrapMode:Text.Wrap;Layout.fillWidth:true;textFormat:Text.PlainText;color:theme.warning;text:"Amounts will stay the same. For example, CAD 20 becomes GBP 20."}
            ClearableSearchField {id:currencySearch;onClearRequested:clearSearch();objectName:"currencySearch";placeholderText:"Type a currency code";Layout.fillWidth:true;Accessible.name:"Currency code";onAccepted:if(confirmCurrency.enabled)confirmCurrency.clicked()}
            UsableComboBox {
                id:currencyPick;objectName:"currencyPick";Layout.fillWidth:true;Accessible.name:"Matching currencies"
                model:{var typed=currencySearch.text.toUpperCase();var all=workflow.currencies;var out=[];for(var i=0;i<all.length;i++) if(typed.length===0 || all[i].indexOf(typed)===0) out.push(all[i]);return out}
                onActivated:function(index){currencySearch.text=currencyPick.model[index]}
            }
            RowLayout {
                Button {id:confirmCurrency;objectName:"confirmCurrency";text:"Reassign";enabled:!workflow.busy && workflow.currencies.indexOf(currencySearch.text.toUpperCase())>=0;onClicked:{let code=currencySearch.text.toUpperCase();currencyDialog.close();workflow.command("reassign_currency",{operation:workflow.newIdentity(),currency:code})}}
                Button {objectName:"cancelCurrency";text:"Cancel";onClicked:currencyDialog.close()}
            }
        }
    }
    HelpDialog {
        id:acceptanceDialog;objectName:"acceptanceDialog";title:"Accept transactions?";onRejected:{commitBeforeQuit=false;installAfterQuit=false}
        helpTarget:"help:accept-transactions#when-review-still-has-questions"
        modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,700)
        height:Math.min(window.height-48,480)
        ColumnLayout {anchors.fill:parent
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:"Accept new transactions across all accounts."}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;visible:(s.reviewCount||0)>0;text:(s.reviewCount||0)+" review questions remain. Accepting does not resolve possible duplicates or link suggested transfers."}
            ListView {Layout.fillWidth:true;Layout.fillHeight:true;clip:true;model:acceptanceDialogRows
                ScrollBar.vertical:UsableScrollBar {}
                delegate:Label {required property var modelData;required property int index;objectName:"acceptanceWarning_"+index;width:ListView.view.width-20;wrapMode:Text.Wrap;padding:8;textFormat:Text.PlainText
                    text:modelData.text}
            }
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;visible:(s.importFailures||0)>0;text:(s.importFailures||0)+" import problems will remain after accepting."}
            RowLayout {
                Button {objectName:"acceptAnyway";text:"Accept anyway";visible:!!s.canIgnoreWarnings;enabled:!workflow.busy && (s.newTransactions||0)>0
                    onClicked:{acceptanceDialog.close();workflow.command("commit",{ignoreWarnings:true})}}
                Button {objectName:"returnToReview";text:"Return to review";onClicked:{commitBeforeQuit=false;installAfterQuit=false;acceptanceDialog.close();reviewSheet.open()}}
            }
        }
    }
    HelpDialog {
        id:mappedTransferConfirm;objectName:"mappedTransferConfirm";title:"Set up imported transfers?"
        helpTarget:"help:review-duplicates-transfers#is-it-a-payment-between-accounts"
        modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,720)
        ColumnLayout {anchors.fill:parent
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:"Use the account names and mappings from this import to link matching transfer postings. Matching requires the same date, currency and opposite amounts."}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:"iSpentIt also creates the other side of unresolved explicit transfers when the destination is known. This can add transactions and change the displayed balances in destination accounts. It does not accept transactions."}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:"Transfer setup checks accounts across this file: "+(s.accounts||[]).map(a=>a.name).join(", ")}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:"Transfers that cannot be set up remain for review. This is not a search for similar payments."}
            RowLayout {
                Button {objectName:"confirmMappedTransfers";text:"Set up transfers";enabled:!workflow.busy && !!s.importGroup && s.importGroup.unresolvedTransfers>0
                    onClicked:{mappedTransferConfirm.close();guard(function(){workflow.command("group_resolve_transfers",{group:s.importGroup.id})})}}
                Button {text:"Cancel";onClicked:mappedTransferConfirm.close()}
            }
        }
    }
    function reviewAccountName(id) {let a=(s.accounts||[]).concat(s.archivedAccounts||[]).find(a=>a.id===id);return a?a.name:"Account"}
    function accountImports(account) {
        return (s.undoableImports||[]).filter(item=>(item.accounts||[]).indexOf(account)>=0)
    }
    property string importUndoLabel: ""
    function requestImportUndo(item) {
        importUndoLabel=item.label
        workflow.command("preview_import_undo",{source:item.source})
    }
    function openImportUndoPicker() {
        importUndoAccount.currentIndex=Math.max(0,(s.accounts||[]).findIndex(a=>a.id===(s.accountId||"")))
        importUndoPicker.open()
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#undo-a-mistaken-import"
        id:importUndoPicker;objectName:"importUndoPicker";title:"Undo import";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,720);height:Math.min(window.height-48,480)
        ColumnLayout {anchors.fill:parent
            Label {text:"Account"}
            UsableComboBox {id:importUndoAccount;objectName:"importUndoAccount";Layout.fillWidth:true;model:s.accounts||[];textRole:"name";enabled:!workflow.busy}
            Label {text:"Imports involving this account, newest first. Undo affects the entire file import, including its other accounts.";Layout.fillWidth:true;wrapMode:Text.Wrap}
            ListView {id:importUndoList;objectName:"importUndoList";Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:6
                model:accountImports(((s.accounts||[])[importUndoAccount.currentIndex]||{}).id||"")
                ScrollBar.vertical:ScrollBar {policy:ScrollBar.AsNeeded}
                delegate:RowLayout {required property var modelData;required property int index;width:ListView.view.width;spacing:12
                    Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:(index===0?"Latest · ":"")+modelData.label}
                    Button {objectName:"importUndoChoice_"+index;text:"Undo…";enabled:!workflow.busy;onClicked:requestImportUndo(modelData)}
                }
                Label {anchors.centerIn:parent;visible:importUndoList.count===0;text:"No imports available to undo."}
            }
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;visible:errorDialog===importUndoPicker && workflow.error.length>0;text:visible?workflow.error:"";color:theme.error}
            Button {text:"Close";enabled:!workflow.busy;onClicked:importUndoPicker.close()}
        }
    }
    HelpDialog {
        helpTarget: "help:bring-in-transactions#undo-a-mistaken-import"
        id:importUndoConfirm;objectName:"importUndoConfirm";title:"Undo this import?";modal:true;anchors.centerIn:parent;width:Math.min(window.width-48,640)
        closePolicy:workflow.busy?Popup.NoAutoClose:Popup.CloseOnEscape
        ColumnLayout {anchors.fill:parent
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:importUndoLabel}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:"New transactions to remove: "+((s.importUndoPreview||{}).transactions||0)+". Import problems to remove: "+((s.importUndoPreview||{}).failures||0)+". Transfer matches made by this import will be undone.\nAffected accounts: "+(((s.importUndoPreview||{}).accounts)||[]).map(function(id){let a=(s.accounts||[]).concat(s.archivedAccounts||[]).find(a=>a.id===id);return a?a.name:id}).join(", ")+"."}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;visible:errorDialog===importUndoConfirm && workflow.error.length>0;text:visible?workflow.error:"";color:theme.error}
            RowLayout {
                Button {objectName:"confirmImportUndo";text:"Undo import";enabled:!workflow.busy;onClicked:workflow.command("undo_import",{source:(s.importUndoPreview||{}).source,token:(s.importUndoPreview||{}).token})}
                Button {text:"Cancel";enabled:!workflow.busy;onClicked:importUndoConfirm.close()}
            }
        }
    }
    HelpDialog {
        helpTarget: "help:accept-transactions#choose-the-action-you-mean"
        id:discardDialog;objectName:"discardImportDialog";width:Math.min(window.width-48,640);title:"Discard new transactions in this account?";modal:true;anchors.centerIn:parent
        property string previewToken:""
        onOpened:previewToken=(s.rollback||{}).token||""
        standardButtons:Dialog.Ok|Dialog.Cancel
        Label {width:discardDialog.availableWidth;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:"Remove "+((s.rollback||{}).transactions||0)+" transactions not yet accepted and "+((s.rollback||{}).failures||0)+" import problems from "+(s.name||"")+". Matching transactions created by iSpentIt may also be deleted. Transactions kept by another account's import and all accepted transactions remain.\nAffected accounts: "+(((s.rollback||{}).accounts)||[]).map(function(id){let match=(s.accounts||[]).find(function(a){return a.id===id});return match?match.name:id}).join(", ")+"."}
        onAccepted:workflow.command("discard",{token:previewToken})
    }
    HelpDialog {
        helpTarget: "help:look-after-your-work#checking-could-not-finish-on-quit"
        id:closeAuditFailure;objectName:"closeAuditFailure";title:"Couldn’t close the file";modal:true;anchors.centerIn:parent;width:540
        ColumnLayout {anchors.fill:parent
            Label {Layout.fillWidth:true;text:errorDialog===closeAuditFailure?workflow.error:"";wrapMode:Text.Wrap;textFormat:Text.PlainText}
            Label {Layout.fillWidth:true;text:"iSpentIt couldn’t finish closing the file. Return to try again, or quit and let iSpentIt check it when you reopen it.";wrapMode:Text.Wrap}
            RowLayout {
                Button {text:"Return";onClicked:closeAuditFailure.reject()}
                Button {objectName:"closeAuditQuitAnyway";text:"Quit anyway";onClicked:{closeAuditFailure.accept();beginQuit(true)}}
            }
        }
        onRejected: installAfterQuit=false
    }
    HelpDialog {
        helpTarget: "help:accept-transactions#leave-them-new-and-return-later"
        id:quitCommit;objectName:"quitCommitDialog";title:"Accept transactions before quitting?";modal:true;anchors.centerIn:parent;width:520
        Label {width:480;wrapMode:Text.Wrap;text:"Your transactions are already saved. Accept them in all accounts now, or leave them for review next time."}
        footer:DialogButtonBox {
            alignment:Qt.AlignRight;spacing:8
            Button {objectName:"quitCommitYes";text:"Accept and quit";onClicked:{quitCommit.accept();commitBeforeQuit=true;requestCommit()}}
            Button {objectName:"quitCommitNo";text:"Quit without accepting";onClicked:{quitCommit.accept();beginQuit()}}
            Button {objectName:"quitCommitCancel";text:"Cancel";onClicked:quitCommit.reject()}
        }
        onRejected: installAfterQuit=false
    }
    Dialog {
        id:updateAvailableDialog;objectName:"updateAvailableDialog";title:"Update available";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,520);standardButtons:Dialog.NoButton
        ColumnLayout {
            width:updateAvailableDialog.availableWidth
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;visible:workflow.updates.message.length>0;text:workflow.updates.message}
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;visible:workflow.updates.detail.length>0;text:workflow.updates.detail}
            ProgressBar {Layout.fillWidth:true;visible:workflow.updates.downloading;from:0;to:1;indeterminate:workflow.updates.progress<0;value:Math.max(0,workflow.updates.progress)}
            RowLayout {
                Button {objectName:"updateInstall";text:"Install";enabled:!workflow.updates.busy;onClicked:workflow.updates.install()}
                Button {objectName:"updateSkip";text:"Skip this version";enabled:!workflow.updates.busy;onClicked:{workflow.updates.skipThisVersion();updateAvailableDialog.close()}}
                Button {objectName:"updateStopChecking";text:"Stop checking";enabled:!workflow.updates.busy;onClicked:{workflow.updates.stopChecking();updateAvailableDialog.close()}}
                Button {objectName:"updateCancelDownload";text:"Cancel";visible:workflow.updates.downloading;onClicked:workflow.updates.cancelDownload()}
            }
        }
    }
    Dialog {
        id:updateStatusDialog;objectName:"updateStatusDialog";title:"iSpentIt";modal:true;anchors.centerIn:parent
        width:Math.min(window.width-48,480);standardButtons:Dialog.Ok
        Label {width:updateStatusDialog.availableWidth;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:workflow.updates.message}
    }
    Shortcut {
        sequences:[StandardKey.Undo]
        enabled:!reviewSheet.visible && !actionUndoConfirm.visible && (!!s.canUndoAction) && !workflow.busy && !(window.activeFocusItem && typeof window.activeFocusItem.undo === "function")
        onActivated:undoEdit()
    }
    Shortcut {
        sequences:[StandardKey.Redo]
        enabled:!reviewSheet.visible && !!s.canRedoAction && !workflow.busy && !actionUndoConfirm.visible && !(window.activeFocusItem && typeof window.activeFocusItem.redo === "function")
        onActivated:redoEdit()
    }
    property var exclusionEndpoint: ({})
    property var exclusionEditing: ({})
    property bool exclusionPreviewed: false
    function openLinkExclusion(row, rule) {
        exclusionEndpoint=row||({})
        exclusionEditing=rule||{identity:"",field:"payee",expression:row.payee||"",account:"0",regex:false,endpointAccount:row.account}
        exclusionPreviewed=false
        exclusionField.currentIndex=exclusionEditing.field==="memo"?1:0
        exclusionText.text=exclusionEditing.expression||""
        exclusionRegex.checked=!!exclusionEditing.regex
        exclusionAccount.checked=exclusionEditing.account!=="0"
        linkExclusionDialog.open()
    }
    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#is-it-a-payment-between-accounts"
        id:linkExclusionDialog;objectName:"linkExclusionDialog";title:"Don't suggest links";modal:true;anchors.centerIn:parent;width:Math.min(window.width-40,760);height:Math.min(window.height-40,620)
        onRejected:workflow.command("link_exclusion_cancel")
        contentItem:ColumnLayout {
            Label {text:"Hide suggested links when either transaction matches this condition. Transfers still waiting for a bank transaction remain in Review.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            UsableComboBox {id:exclusionField;objectName:"exclusionField";model:["Payee","Memo (including split memos)"];onActivated:{exclusionPreviewed=false;if(!exclusionEditing.identity)exclusionText.text=currentIndex===0?(exclusionEndpoint.payee||""):(exclusionEndpoint.memo||((exclusionEndpoint.splits||[]).find(function(part){return !!part.memo})||{}).memo||"")}}
            NavigableTextField {id:exclusionText;objectName:"exclusionText";Layout.fillWidth:true;placeholderText:"Matching condition";onTextEdited:exclusionPreviewed=false;Accessible.name:"Link exclusion condition"}
            CheckBox {id:exclusionRegex;objectName:"exclusionRegex";text:"Regular expression";onToggled:exclusionPreviewed=false}
            CheckBox {id:exclusionAccount;objectName:"exclusionAccount";text:"Only in this account";onToggled:exclusionPreviewed=false}
            Label {text:"Matches the whole field. Capitalization is ignored; spaces and punctuation must match.";wrapMode:Text.Wrap;Layout.fillWidth:true}
            RowLayout {
                Button {text:"Preview";objectName:"previewLinkExclusion";enabled:!workflow.busy;onClicked:{exclusionPreviewed=true;workflow.command("link_exclusion_preview",{identity:exclusionEditing.identity,field:exclusionField.currentIndex===0?"payee":"memo",expression:exclusionText.text,regex:exclusionRegex.checked,account:exclusionAccount.checked?(exclusionEditing.endpointAccount||exclusionEditing.account!=="0" && exclusionEditing.account||s.accountId):"0",removed:!!exclusionEditing.removed})}}
                Label {text:exclusionPreviewed && (s.linkExclusionPreview||{}).ready?((s.linkExclusionPreview.comparisons||[]).length+" affected comparisons"):"Preview before saving"}
            }
            ListView {Layout.fillWidth:true;Layout.fillHeight:true;clip:true;model:exclusionPreviewed?((s.linkExclusionPreview||{}).comparisons||[]):[];ScrollBar.vertical:UsableScrollBar {} delegate:Label {required property string modelData;width:ListView.view.width;text:modelData;textFormat:Text.PlainText;wrapMode:Text.Wrap}}
            Label {text:errorDialog===linkExclusionDialog?workflow.error:"";visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
        }
        footer:DialogButtonBox {
            Button {text:exclusionEditing.removed?"Remove exclusion":"Save";objectName:"saveLinkExclusion";enabled:!workflow.busy && exclusionPreviewed && !!(s.linkExclusionPreview||{}).ready;onClicked:workflow.command("link_exclusion_save")}
            Button {text:"Cancel";onClicked:{workflow.command("link_exclusion_cancel");linkExclusionDialog.close()}}
        }
    }
    // Duplicate comparison is independent of the ledger's financial selection.
    readonly property var duplicateRows: {
        let rows={}
        for(const q of (s.reviewQuestions||[]))if(q.kind==="same")
            for(const row of q.rows)rows[row.key]=Object.assign({},row,{question:q.key})
        return rows
    }
    readonly property var transferDoubleRows: s.transferDoubles||({})
    readonly property var mergedRows: s.mergedRows||({})
    readonly property var linkedRows: s.linkedRows||({})
    onDuplicateRowsChanged: {if(!duplicateRows[duplicateOriginKey]){duplicateOriginKey=duplicateRows[duplicateFocusKey]?duplicateFocusKey:"";duplicateCandidateKey=""}}
    property string duplicateOriginKey: ""
    property string duplicateCandidateKey: ""
    property string transferPeerKey: ""
    property var pendingDuplicateReveal: null
    property var pendingTransferMerge: null
    property bool transferMergeAnnounced: false
    property var pendingMissingDestination: null
    readonly property string duplicateFocusKey: s.selectionFocusKey||""
    readonly property var duplicateOrigin: duplicateRows[duplicateOriginKey] && duplicateRows[duplicateOriginKey].account===s.accountId?duplicateRows[duplicateOriginKey]:null
    readonly property var duplicateCandidates: duplicateOrigin?(duplicateOrigin.duplicateCandidates||[]).map(key=>duplicateRows[key]).filter(row=>!!row):[]
    readonly property var duplicateCandidate: duplicateCandidates.find(row=>row.key===duplicateCandidateKey)||(duplicateCandidates.length===1?duplicateCandidates[0]:null)
    readonly property var duplicatePair: duplicateOrigin && duplicateCandidate?[duplicateOrigin,duplicateCandidate]:[]
    readonly property var duplicateSurvivor: automaticSurvivor(duplicatePair)
    readonly property var duplicateBalances: s.duplicateBalances||({})
    function duplicatePostingStatus(row) {
        const balance=duplicateBalances[row.key]
        return (row.committed?"Accepted":"New")+(balance?" · Balance "+balance:"")
    }
    readonly property var transferOrigin: {
        const row=transferDoubleRows[duplicateFocusKey]
        return row && String(row.account)===String(s.accountId)?row:null
    }
    readonly property var transferPeer: {
        if(!transferOrigin)return null
        const peers=transferOrigin.peers||[]
        const selected=(s.selection||[]).map(row=>row.batch+":"+row.ordinal)
        const chosen=peers.find(peer=>selected.indexOf(peer.key)>=0 && peer.key!==duplicateFocusKey)
        if(chosen)return chosen
        const pinned=peers.find(peer=>peer.key===transferPeerKey)
        if(pinned)return pinned
        return peers.length===1?peers[0]:null
    }
    readonly property bool transferDoublesInAccount: Object.keys(transferDoubleRows).some(key=>String(transferDoubleRows[key].account)===String(s.accountId))
    onDuplicateFocusKeyChanged: {
        transferPeerKey=""
        if(pendingDuplicateReveal)return
        if(duplicateOrigin && duplicateCandidates.some(row=>row.key===duplicateFocusKey))duplicateCandidateKey=duplicateFocusKey
        else if(duplicateFocusKey!==duplicateOriginKey){duplicateOriginKey=duplicateRows[duplicateFocusKey]?duplicateFocusKey:"";duplicateCandidateKey=""}
    }
    function selectionIdentityKeys() {
        return (s.selection||[]).map(row=>row.batch+":"+row.ordinal)
    }
    function transferPair(keys) {
        if(!keys.length || !transferDoubleRows[keys[0]])return null
        const peers=transferDoubleRows[keys[0]].peers||[]
        if(keys.length===1)return peers.length===1?peers[0]:null
        if(keys.length===2)return peers.find(peer=>peer.key===keys[1])||null
        return null
    }
    function ledgerMergeEnabled() {
        if(s.readOnly || workflow.busy)return false
        const rows=s.selection||[]
        const keys=selectionIdentityKeys()
        if(transferPair(keys))return true
        if(duplicateCandidate && duplicateOrigin && keys.length>0 && keys.every(key=>key===duplicateOrigin.key || key===duplicateCandidate.key))return true
        if(keys.length>=2)return true
        if(keys.length===1 && (transferDoubleRows[keys[0]] || (duplicateOrigin && duplicateOrigin.key===keys[0])))return true
        return false
    }
    function ledgerMerge() {
        const rows=s.selection||[]
        const keys=selectionIdentityKeys()
        const pair=transferPair(keys)
        if(pair){
            if(pair.needsSplit){workspaceFeedback="This payment has more than one split. Open Review and choose Split to link.";return}
            pendingTransferMerge=pair
            ledgerTransferMerge.open()
            return
        }
        if(rows.length===2 && rows.filter(row=>String(row.batch).startsWith("~transfer-")).length===1){
            workflow.command("review_rejected_merge_preview")
            return
        }
        if(keys.some(key=>transferDoubleRows[key])){
            workspaceFeedback=keys.length<2?"Select both rows of this payment.":"These rows are different payments. Select one pair."
            return
        }
        if(rows.some(row=>String(row.batch).indexOf("~transfer-")===0)){
            workspaceFeedback="Select the bank transaction and the extra entry of this payment, then choose Merge."
            return
        }
        if(duplicateCandidate && duplicateOrigin && keys.every(key=>key===duplicateOrigin.key || key===duplicateCandidate.key)){
            resolveLedgerDuplicate("merge",false)
            return
        }
        if(keys.length>=2){answerReview({key:"selected"},"merge",rows);return}
        if(duplicateOrigin && !duplicateCandidate)workspaceFeedback="Choose the matching transaction first."
    }
    function confirmTransferMerge() {
        const pair=pendingTransferMerge
        if(!pair)return
        pendingTransferMerge=null
        ledgerTransferMerge.close()
        guard(function(){
            captureLedgerView("review")
            if(pair.rejectedMerge)workflow.command("review_answer",pair.args)
            else {
                transferMergeAnnounced=true
                workflow.command("review_link_preview",{question:pair.question,generation:s.reviewGeneration,answer:"link",selected:[{batch:pair.originBatch,ordinal:pair.originOrdinal},{batch:pair.counterpartBatch,ordinal:pair.counterpartOrdinal}],leftAllocation:pair.leftAllocation||"",rightAllocation:pair.rightAllocation||""})
            }
        })
    }
    function showTransferPeer() {
        const peer=transferPeer
        const origin=transferOrigin
        if(!peer || !origin)return
        showDuplicateInLedger({batch:peer.batch,ordinal:peer.ordinal,account:s.accountId,key:peer.key},{key:origin.key,batch:origin.batch,ordinal:origin.ordinal,account:s.accountId})
    }
    function nextTransferDouble() {
        const rows=Object.keys(transferDoubleRows).map(key=>transferDoubleRows[key]).filter(row=>String(row.account)===String(s.accountId))
        let positions={}
        for(let i=0;i<ledger.count;++i){const row=workflow.rowIdentity(i);positions[row.batch+":"+row.ordinal]=i}
        rows.sort((a,b)=>(positions[a.batch+":"+a.ordinal]===undefined?ledger.count:positions[a.batch+":"+a.ordinal])-(positions[b.batch+":"+b.ordinal]===undefined?ledger.count:positions[b.batch+":"+b.ordinal]))
        const index=rows.findIndex(row=>row.key===duplicateFocusKey)
        if(rows.length){
            const next=rows[(index+1)%rows.length]
            showDuplicateInLedger({batch:next.batch,ordinal:next.ordinal,account:s.accountId,key:next.key},{key:next.key,batch:next.batch,ordinal:next.ordinal,account:s.accountId})
        }
    }
    function automaticSurvivor(rows) {
        if(rows.length<2)return null
        // Independent protections must agree before choosing automatically.
        let protectedRows=rows.filter(row=>row.transferLinked || row.manual || row.committed)
        if(protectedRows.length)return protectedRows.length===1?protectedRows[0]:null
        let ordered=rows.filter(row=>Number(row.importOrder)>0).slice().sort((a,b)=>Number(a.importOrder)-Number(b.importOrder))
        return ordered.length===rows.length && Number(ordered[0].importOrder)<Number(ordered[1].importOrder)?ordered[0]:null
    }
    function showDuplicateInLedger(row, origin) {
        guard(function(){
            pendingDuplicateReveal={row:row,origin:origin||row}
            const index=row.account===s.accountId?workflow.occurrenceIndex(row.batch,row.ordinal):-1
            if(index>=0 && currentPage==="ledger"){
                workflow.command("select",{row:index});duplicateOriginKey=(origin||row).key;duplicateCandidateKey=origin && origin.key!==row.key?row.key:""
                pendingDuplicateReveal=null;editorClosed=true;ledger.positionViewAtIndex(index,ListView.Contain);return
            }
            workflow.command("select_account",{id:row.account,reveal:true,batch:row.batch,ordinal:row.ordinal})
        })
    }
    function resolveLedgerDuplicate(answer, all) {
        if(!duplicateOrigin || (!all && !duplicateCandidate))return
        const origin=duplicateOrigin, pair=duplicatePair.slice()
        guard(function(){captureLedgerView("review");answerReview({key:origin.question},answer,all?[origin]:pair)})
    }
    function nextLedgerDuplicate() {
        const rows=Object.values(duplicateRows).filter(row=>row.account===s.accountId)
        let positions={}
        for(let i=0;i<ledger.count;++i){const row=workflow.rowIdentity(i);positions[row.batch+":"+row.ordinal]=i}
        rows.sort((a,b)=>(positions[a.key]===undefined?ledger.count:positions[a.key])-(positions[b.key]===undefined?ledger.count:positions[b.key]))
        const index=rows.findIndex(row=>row.key===duplicateOriginKey)
        if(rows.length)showDuplicateInLedger(rows[(index+1)%rows.length])
    }
    property var reviewDuplicateRecord: null
    // Inspect leaves Review. Keep staged matches until Back returns, or until a later page leaves that trip.
    property bool suppressReviewSelectionClear: false
    property bool reviewReturnPending: false
    property var pendingReviewLedger: null
    function inspectReviewTransaction(row, edit) {
        guard(function(){
            captureReviewView()
            reviewScrollPosition=reviewQuestions.contentY
            reviewReturnPending=true
            suppressReviewSelectionClear=true
            editorClosed=true
            const decide=row.issueAction==="duplicate" || row.issueAction==="repair"
            pendingReviewLedger={batch:row.batch,ordinal:row.ordinal,edit:!!edit,decide:decide}
            workflow.command("select_account",{id:row.account,reveal:true,batch:row.batch,ordinal:row.ordinal,sourceOnly:decide})
        })
    }
    property real reviewScrollPosition: 0
    property var reviewPending: ({})
    property var reviewSurvivors: []
    property var reviewBatch: ({})
    property var reviewRowChoices: ({})
    property var reviewLinkChoices: ({})
    property var reviewLinkHolds: ({})
    property string reviewSelectionGeneration: String(s.reviewGeneration||"")
    onReviewSelectionGenerationChanged: {reviewSurvivor.close();Qt.callLater(reconcileReviewDecisions)}
    readonly property var reviewDecisionQuestions: s.reviewReady===false?null:s.reviewQuestions
    onReviewDecisionQuestionsChanged: Qt.callLater(reconcileReviewDecisions)
    onCurrentPageChanged: {
        categoryVisitAdditions=[];categorySort="ascending"
        if(currentPage!=="ledger")reviewDuplicateRecord=null
        if(currentPage==="review") {
            Qt.callLater(reconcileReviewDecisions)
            if(reviewReturnPending){reviewReturnPending=false;reviewViewRestoring=true;Qt.callLater(function(){restoreReviewView();reviewViewRestoring=false})}
            if(s.reviewReady===false && !workflow.busy)workflow.command("review_load")
        } else if(suppressReviewSelectionClear) suppressReviewSelectionClear=false
        else {reviewBatch=({});reviewRowChoices=({});reviewLinkChoices=({});reviewLinkHolds=({});reviewReturnPending=false;if(reviewPending.batchIntent)reviewSurvivor.close()}
    }
    property var reviewViewport: ({})
    property bool reviewViewRestoring: false
    function reviewVisibleIndex() {
        let index=reviewQuestions.indexAt(1,reviewQuestions.contentY+1)
        return index>=0?index:reviewQuestions.indexAt(1,reviewQuestions.contentY+reviewQuestions.spacing+1)
    }
    function captureReviewView() {
        if(currentPage!=="review")return
        let index=reviewVisibleIndex()
        if(index<0)index=0
        let item=reviewQuestions.itemAtIndex(index)
        reviewViewport={keys:orderedReviewQuestions().map(q=>q.key),index:index,offset:item?reviewQuestions.contentY-item.y:0}
    }
    function restoreReviewView() {
        let keys=reviewViewport.keys||[], rows=orderedReviewQuestions(), index=-1
        for(let i=reviewViewport.index||0;i<keys.length && index<0;i++)index=rows.findIndex(q=>q.key===keys[i])
        if(index<0)for(let i=(reviewViewport.index||0)-1;i>=0 && index<0;i--)index=rows.findIndex(q=>q.key===keys[i])
        reviewQuestions.forceLayout()
        if(index>=0){reviewQuestions.positionViewAtIndex(index,ListView.Begin);reviewQuestions.forceLayout();let item=reviewQuestions.itemAtIndex(index);reviewQuestions.contentY=(item?item.y:reviewQuestions.contentY)+(reviewViewport.offset||0)}
        else reviewQuestions.contentY=0
        reviewQuestions.contentY=Math.max(reviewQuestions.originY,Math.min(reviewQuestions.contentY,reviewQuestions.originY+Math.max(0,reviewQuestions.contentHeight-reviewQuestions.height)))
    }
    function unmatchedTransferWarning(warning) {
        return !!warning && warning.reason==="This transfer has not been matched to an imported transaction."
    }
    function unmatchedTransferLine(account, count) {
        const name=reviewAccountName(account)
        return count===1?name+". There is 1 unmatched transfer transaction.":name+". There are "+count+" unmatched transfer transactions."
    }
    readonly property var reviewProblemRows: {
        let represented={}
        for(let q of s.reviewQuestions||[]) {
            if(q.kind==="notice")continue
            represented[q.account+":"+q.batch+":"+q.ordinal]=true
            for(let row of q.rows)represented[row.account+":"+row.batch+":"+row.ordinal]=true
        }
        return (s.acceptanceWarnings||[]).filter(w=>!w.missingDestination && !unmatchedTransferWarning(w) &&
            !represented[w.account+":"+w.batch+":"+w.ordinal])
    }
    readonly property var acceptanceDialogRows: {
        const warnings=s.acceptanceWarnings||[]
        const counts={}
        for(const warning of warnings) if(unmatchedTransferWarning(warning)) counts[warning.account]=(counts[warning.account]||0)+1
        const seen={}
        const rows=[]
        for(const warning of warnings) {
            if(unmatchedTransferWarning(warning)) {
                if(seen[warning.account]) continue
                seen[warning.account]=true
                rows.push({text:unmatchedTransferLine(warning.account, counts[warning.account])})
                continue
            }
            rows.push({text:(warning.missingDestination?warning.reason:reviewAccountName(warning.account)+" · "+warning.reason)+(warning.overridable?"":" — Must be fixed before accepting")})
        }
        return rows
    }
    readonly property var missingDestinationWarningRows: (s.acceptanceWarnings||[]).filter(function(w){return !!w.missingDestination})
    function reviewCountText() {
        if(s.reviewReady===false)return "Review"
        const questions=s.reviewCount||0
        const warnings=missingDestinationWarningRows.length
        return "Review ("+questions+")"+(warnings>0?" ["+warnings+"]":"")
    }
    function reviewCountAccessibleName() {
        if(s.reviewReady===false)return "Review"
        const questions=s.reviewCount||0
        const warnings=missingDestinationWarningRows.length
        let name="Review, "+questions+(questions===1?" question":" questions")
        if(warnings>0)name+=", "+warnings+(warnings===1?" warning":" warnings")
        return name
    }
    function openMissingDestination(item) {
        guard(function(){
            const index=item.account===s.accountId?workflow.occurrenceIndex(item.batch,item.ordinal):-1
            if(index>=0 && currentPage==="ledger"){
                workflow.command("select",{row:index})
                ledger.positionViewAtIndex(index,ListView.Contain)
                return
            }
            pendingMissingDestination={batch:item.batch,ordinal:item.ordinal}
            workflow.command("select_account",{id:item.account,reveal:true,batch:item.batch,ordinal:item.ordinal})
        })
    }
    function reviewProblems() {return reviewProblemRows}
    readonly property var orderedReviewRows: {
        const order={same:0,link:1,notice:2,correction:3}
        const questions=s.reviewQuestions||[], components=reviewLinkComponents(questions)
        // Keep related cards adjacent without moving inferred mirrors into the
        // initial one-to-one section when a checkbox is clicked.
        return questions.map((question,index)=>({question:question,index:index})).sort((a,b)=>order[a.question.kind]-order[b.question.kind] || (a.question.kind==="link"?(Number(!reviewLinkHolds[a.question.key])-Number(!reviewLinkHolds[b.question.key]) || components[a.question.key]-components[b.question.key]):0) || a.index-b.index).map(item=>item.question)
    }
    function orderedReviewQuestions() {return orderedReviewRows}
    function samePostedDate(rows) {
        return !!rows && rows.length>0 && rows.every(function(row){return row.date===rows[0].date})
    }
    function selectableMerges() {
        let result=[]
        for(let q of s.reviewQuestions||[]) {
            if(q.kind!=="same" || q.rows.length!==2 || reviewBatch[q.key] || !samePostedDate(q.rows))continue
            if(automaticSurvivor(q.rows))result.push({question:q,rows:q.rows})
        }
        return result
    }
    // A larger question contributes a pair only when exactly two rows are checked
    // and one of them is the single accepted, manual, or linked row. Two new rows,
    // two accepted rows, and any other count stay with that question.
    function obviousPairSurvivor(rows) {
        if(!rows || rows.length!==2)return null
        let kept=rows.filter(row=>row.transferLinked || row.manual || row.committed)
        return kept.length===1?kept[0]:null
    }
    function checkedObviousPairs() {
        let result=[]
        for(let q of s.reviewQuestions||[]) {
            if(q.kind!=="same" || q.rows.length<3 || reviewBatch[q.key])continue
            let chosen=reviewRowChoices[q.key]||[]
            let survivor=obviousPairSurvivor(chosen)
            if(!survivor)continue
            result.push({question:q.key,generation:s.reviewGeneration,answer:"merge",selected:chosen,groupSize:q.rows.length,survivor:survivor,batchIntent:true})
        }
        return result
    }
    function mergePairGroups() {
        return Object.keys(reviewBatch).map(function(key){return reviewBatch[key]}).concat(checkedObviousPairs())
    }
    function reviewMergeLabel(kind, rows, chosen) {
        if(kind!=="same")return "Link"
        if(rows.length===2)return "Merge 2 rows"
        if(!chosen || chosen.length<2)return "Select rows to merge"
        return "Merge "+chosen.length+" selected rows"+(automaticSurvivor(chosen)?"":"…")
    }
    function reviewRowId(row) {return row.batch+":"+row.ordinal}
    function reviewLinkComponents(questions) {
        const parents=questions.map((q,i)=>i), owners={}
        function root(i) {while(parents[i]!==i){parents[i]=parents[parents[i]];i=parents[i]}return i}
        for(let i=0;i<questions.length;++i) {
            const q=questions[i]
            if(q.kind!=="link")continue
            for(const row of q.rows) {
                const id=reviewRowId(row)
                if(owners[id]!==undefined) {
                    const a=root(i), b=root(owners[id]);parents[Math.max(a,b)]=Math.min(a,b)
                } else owners[id]=i
            }
        }
        const result={}
        for(let i=0;i<questions.length;++i)result[questions[i].key]=root(i)
        return result
    }
    function releaseRelatedMirrors(choices, key, deferCleared) {
        const components=reviewLinkComponents(s.reviewQuestions||[])
        for(const other of Object.keys(choices))
            if(choices[other].auto && components[other]===components[key]) {
                if(deferCleared)choices[other]={action:"undecided",auto:true}
                else delete choices[other]
            }
    }
    function linkChoiceIndex(question) {
        const choice=question?reviewLinkChoices[question.key]:null
        return choice && choice.action==="link"?choice.index:-1
    }
    function decisionFingerprint(rows) {return JSON.stringify(rows)}
    readonly property var waitingTransferAccounts: {
        const accounts=new Set()
        for(const q of (s.reviewQuestions||[]))if(q.waitingAccount)accounts.add(q.waitingAccount)
        return Array.from(accounts, id=>({id:id,name:reviewAccountName(id)}))
    }
    function selectWaitingTransfers(questions, checked) {
        const choices=Object.assign({},reviewLinkChoices)
        for(const q of questions) {
            if(checked)choices[q.key]={action:"accept_missing",account:q.waitingAccount,fingerprint:decisionFingerprint(q.rows)}
            else delete choices[q.key]
        }
        reviewLinkChoices=choices
    }
    function makeLinkDecision(q, index, automatic) {
        const row=q.rows[index]
        return {action:"link",index:index,auto:automatic,partner:reviewRowId(row),
            left:row.suggestedLeftAllocation||"",right:row.suggestedRightAllocation||"",
            fingerprint:decisionFingerprint([q.rows[0],row])}
    }
    function reconcileReviewDecisions() {
        if(currentPage!=="review" || s.reviewReady===false)return
        const questions=s.reviewQuestions||[]
        const next={}, ranks=Object.assign({},reviewLinkHolds)
        for(const q of questions) {
            const old=reviewLinkChoices[q.key]
            if(q.waitingAccount && old) {
                next[q.key]=old.action==="accept_missing" && old.account===q.waitingAccount &&
                    decisionFingerprint(q.rows)===old.fingerprint?old:{action:"changed"}
            } else if(q.kind==="link" && q.rows.length>1 && old) {
                if(old.action==="link") {
                    const index=q.rows.findIndex(row=>reviewRowId(row)===old.partner)
                    next[q.key]=index>0 && decisionFingerprint([q.rows[0],q.rows[index]])===old.fingerprint?Object.assign({},old,{index:index}):{action:"changed"}
                } else if(old.action==="not_linked") {
                    next[q.key]=decisionFingerprint(q.rows)===old.fingerprint?old:{action:"changed"}
                } else next[q.key]=old.action==="accept_missing"?{action:"changed"}:old
            }
        }
        // Preserve duplicate selections by identity too; a saved answer only
        // removes its own question. Submit with the current generation.
        const merges={}, rows={}
        for(const q of questions) {
            const ids=q.rows.map(reviewRowId)
            const chosen=reviewRowChoices[q.key]
            if(chosen && chosen.every(row=>ids.indexOf(reviewRowId(row))>=0))rows[q.key]=chosen
            const batch=reviewBatch[q.key]
            if(batch && batch.selected.every(row=>ids.indexOf(reviewRowId(row))>=0))merges[q.key]=Object.assign({},batch,{generation:s.reviewGeneration})
        }
        reviewRowChoices=rows;reviewBatch=merges
        reviewLinkChoices=next;
        if(JSON.stringify(reviewLinkHolds)!==JSON.stringify(ranks))reviewLinkHolds=ranks
        recomputeLinkMirrors(false)
    }
    function recomputeLinkMirrors(followChoices) {
        const questions=(s.reviewQuestions||[]).filter(q=>q.kind==="link" && q.rows.length>1)
        const next=Object.assign({},reviewLinkChoices), ranks=Object.assign({},reviewLinkHolds), used={}
        for(const q of questions) {
            const choice=next[q.key]
            if(choice && choice.action==="link") {
                used[reviewRowId(q.rows[0])]=true;used[choice.partner]=true
            }
        }
        let added=true
        while(added) {
            added=false
            const degree={}, edges=[]
            for(const q of questions) {
                if(next[q.key] || used[reviewRowId(q.rows[0])])continue
                const origin=reviewRowId(q.rows[0])
                for(let i=1;i<q.rows.length;++i) {
                    const partner=reviewRowId(q.rows[i])
                    if(used[partner])continue
                    edges.push({q:q,index:i,origin:origin,partner:partner})
                    degree[origin]=(degree[origin]||0)+1;degree[partner]=(degree[partner]||0)+1
                }
            }
            for(const edge of edges) {
                const q=edge.q, row=q.rows[edge.index]
                if((!followChoices && q.rows.length!==2) || degree[edge.origin]!==1 || degree[edge.partner]!==1 || used[edge.origin] || used[edge.partner])continue
                // Amount differences need an explicit choice and the Link workflow.
                if(!row.suggestedLeftAllocation || !row.suggestedRightAllocation)continue
                next[q.key]=makeLinkDecision(q,edge.index,true);
                if(!followChoices && q.rows.length===2)ranks[q.key]=true
                used[edge.origin]=true;used[edge.partner]=true;added=true
            }
        }
        reviewLinkChoices=next;
        if(JSON.stringify(reviewLinkHolds)!==JSON.stringify(ranks))reviewLinkHolds=ranks
    }
    function stageTransferDecision(q, action) {
        const choices=Object.assign({},reviewLinkChoices)
        releaseRelatedMirrors(choices,q.key,true)
        const components=reviewLinkComponents(s.reviewQuestions||[])
        for(const other of (s.reviewQuestions||[]))
            if(other.kind==="link" && components[other.key]===components[q.key] && !choices[other.key])
                choices[other.key]={action:"undecided",auto:true}
        choices[q.key]={action:action,fingerprint:decisionFingerprint(q.rows)}
        // Cleared automatic suggestions stay undecided across refreshes. Only
        // a subsequent positive partner choice can infer new mirrors.
        reviewLinkChoices=choices
    }
    function reviewLinkConflict(q, index, choices) {
        const origin=reviewRowId(q.rows[0]), partner=reviewRowId(q.rows[index])
        for(const other of (s.reviewQuestions||[])) {
            const choice=choices[other.key]
            if(other.key===q.key || !choice || choice.action!=="link")continue
            const otherOrigin=reviewRowId(other.rows[0])
            if(otherOrigin===origin || otherOrigin===partner || choice.partner===origin || choice.partner===partner) {
                return true
            }
        }
        return false
    }
    function reviewLinkAvailable(q, index) {
        if(!q || q.kind!=="link" || index<1 || index>=q.rows.length)return false
        if(linkChoiceIndex(q)===index)return true
        const choices=Object.assign({},reviewLinkChoices)
        // Automatic mirrors are released when switching partners, so they
        // must not make a switch appear unavailable.
        releaseRelatedMirrors(choices,q.key)
        return !reviewLinkConflict(q,index,choices)
    }
    function selectReviewLink(key, index) {
        const q=(s.reviewQuestions||[]).find(q=>q.key===key)
        if(!q || index<1 || index>=q.rows.length)return
        const current=reviewLinkChoices[key]
        if(current && current.action==="link" && current.index===index) {
            stageTransferDecision(q,"not_linked");return
        }
        const choices=Object.assign({},reviewLinkChoices)
        releaseRelatedMirrors(choices,key)
        if(reviewLinkConflict(q,index,choices)) {
            workspaceFeedback="That transaction already has a pending link. Change that decision first.";return
        }
        choices[key]=makeLinkDecision(q,index,false);reviewLinkChoices=choices
        recomputeLinkMirrors(true)
    }
    function linkSelectedGroups() {
        const result=[]
        for(const q of (s.reviewQuestions||[])) {
            const choice=reviewLinkChoices[q.key]
            if(!choice || q.kind!=="link")continue
            if(choice.action==="accept_missing" && q.waitingAccount===choice.account)
                result.push({question:q.key,generation:s.reviewGeneration,answer:"accept_missing",selected:[]})
            else if(choice.action==="not_linked")result.push({question:q.key,generation:s.reviewGeneration,answer:"not_linked",selected:[]})
            else if(choice.action==="link" && choice.left && choice.right && !choice.requiresImmediate)
                result.push({question:q.key,generation:s.reviewGeneration,answer:"link",selected:[q.rows[0],q.rows[choice.index]],leftAllocation:choice.left,rightAllocation:choice.right})
        }
        return result
    }
    readonly property var stagedReviewGroups: mergePairGroups().concat(linkSelectedGroups())
    readonly property bool hasReviewSelection: Object.keys(reviewBatch).length>0 ||
        Object.values(reviewRowChoices).some(rows=>rows.length>0) ||
        Object.values(reviewLinkChoices).some(choice=>["link","not_linked","accept_missing"].includes(choice.action))
    function reviewDecisionSummary(groups) {
        const merges=groups.filter(g=>g.answer==="merge").length
        const links=groups.filter(g=>g.answer==="link").length
        const rejected=groups.filter(g=>g.answer==="not_linked").length
        const unmatched=groups.length-merges-links-rejected
        const parts=[]
        if(merges)parts.push(merges+(merges===1?" merge":" merges"))
        if(links || rejected)parts.push(links+(links===1?" link":" links")+", "+rejected+" not "+(rejected===1?"a transfer":"transfers"))
        if(unmatched)parts.push(unmatched+" without bank match")
        return parts.join(", ")
    }
    function applyReviewDecisions() {
        const groups=stagedReviewGroups
        if(!groups.length || workflow.busy)return
        captureReviewView();reviewScrollPosition=reviewQuestions.contentY
        workflow.command("review_batch",{groups:groups})
    }
    function clearReviewSelection() {
        reviewBatch=({});reviewRowChoices=({})
        const choices={}
        // A refresh must not recheck suggestions the user just cleared.
        // A later partner choice can still infer links in that group.
        for(const q of (s.reviewQuestions||[]))
            if(q.kind==="link" && q.rows.length>1)choices[q.key]={action:"undecided",auto:true}
        reviewLinkChoices=choices
    }
    function setReviewBatch(args) {
        let values=Object.assign({},reviewBatch);values[args.question]=args;reviewBatch=values
    }
    function selectReviewGroup(question, chosen) {
        if(reviewBatch[question.key]){let values=Object.assign({},reviewBatch);delete values[question.key];reviewBatch=values;return}
        let args={question:question.key,generation:s.reviewGeneration,answer:"merge",selected:chosen,groupSize:(question.rows||chosen).length,batchIntent:true}
        let manual=chosen.filter(row=>row.manual)
        let survivor=automaticSurvivor(chosen)
        if(survivor){args.survivor=survivor;setReviewBatch(args)}
        else {reviewPending=args;reviewSurvivors=manual.length>0?manual:chosen;reviewSurvivor.open()}
    }
    property string workspaceFeedback: "Ready"
    property string ruleValidationError: ""
    // One visible owner for a global operation error. Dialog validation stays
    // beside its controls; closing the dialog returns the error to the status line.
    readonly property var errorDialog: reportsWorkspace.pdfWindow.visible?reportsWorkspace.pdfWindow:statusExplanationDialog.visible?statusExplanationDialog:statusDetails.visible?statusDetails:
        qifExportDialog.visible?qifExportDialog:definitionExportDialog.visible?definitionExportDialog:definitionImportDialog.visible?definitionImportDialog:
        importUndoConfirm.visible?importUndoConfirm:importUndoPicker.visible?importUndoPicker:closeAuditFailure.visible?closeAuditFailure:reviewDifference.visible?reviewDifference:
        linkExclusionDialog.visible?linkExclusionDialog:reapplyDialog.visible?reapplyDialog:
        bulkDialog.visible?bulkDialog:mergePreview.visible?mergePreview:
        changePreview.visible?changePreview:importMapping.visible?importMapping:null
    Dialog {
        id:statusDetails;objectName:"statusDetails";title:"Status";modal:true;anchors.centerIn:parent;width:Math.min(720,window.width-40)
        property string helpTarget: "help:messages-problems"
        contentItem:Label {text:errorDialog===statusDetails?workflow.error:"";textFormat:Text.PlainText;wrapMode:Text.Wrap}
        standardButtons:Dialog.Close
    }
    Dialog {
        id:statusExplanationDialog;objectName:"statusExplanationDialog";title:"Help with this problem";modal:true;anchors.centerIn:parent;width:Math.min(720,window.width-40)
        property string helpTarget: "help:messages-problems"
        contentItem:ColumnLayout {
            Label {objectName:"statusExplanationSentence";text:workflow.error;textFormat:Text.PlainText;wrapMode:Text.Wrap;font.bold:true;Layout.fillWidth:true}
            Label {objectName:"statusExplanationBody";text:workflow.statusExplanation(workflow.error);textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
        }
        standardButtons:Dialog.Ok
    }
    function answerReview(question, answer, chosen) {
        if(currentPage==="ledger")captureLedgerView("review")
        captureReviewView()
        reviewScrollPosition=reviewQuestions.contentY
        let args={question:question.key,generation:s.reviewGeneration,answer:answer,selected:chosen||[],groupSize:(question.rows||chosen||[]).length}
        if(answer==="merge") {
            if(!chosen || chosen.length<2)return
            let survivor=automaticSurvivor(chosen||[])
            if(survivor)args.survivor=survivor
            else {reviewPending=args;reviewSurvivors=chosen;reviewSurvivor.open();return}
        }
        workflow.command("review_answer",args)
    }

    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#is-it-the-same-purchase"
        id:reviewSurvivor;objectName:"reviewSurvivor";title:"Choose the transaction to keep";modal:true;anchors.centerIn:parent;width:Math.min(window.width-64,800);height:Math.min(window.height-64,560)
        contentItem:ColumnLayout {
            Label {objectName:"reviewMergeImpact";Layout.fillWidth:true;wrapMode:Text.Wrap
                text:"Merge these "+(reviewPending.selected||[]).length+" transactions into 1."+((reviewPending.groupSize||0)>(reviewPending.selected||[]).length?" The other "+(reviewPending.groupSize-reviewPending.selected.length)+" transactions will remain unchanged.":"")}
            UsableScrollView {id:survivorScroll;Layout.fillWidth:true;Layout.fillHeight:true;contentWidth:availableWidth
                ColumnLayout {width:survivorScroll.availableWidth;spacing:12
                    Repeater {model:reviewSurvivors;delegate:RowLayout {
                        required property var modelData;required property int index;Layout.fillWidth:true;spacing:12
                        Label {objectName:"reviewKeepDescription_"+index;Layout.fillWidth:true;Layout.minimumWidth:0;wrapMode:Text.WrapAnywhere;textFormat:Text.PlainText
                            text:modelData.date+" · "+modelData.accountName+" · "+modelData.payee+" · "+modelData.total+" "+(modelData.currency||"")+" · "+(modelData.committed?"Accepted":"New")+
                                "\n"+(modelData.splits||[]).map(part=>(part.categoryDisplay||"Uncategorized")+" · "+part.amount+(part.memo?"\n"+part.memo:"")).join("\n")+(modelData.memo?"\nMemo: "+modelData.memo:"")}
                        Button {objectName:"reviewKeep_"+index;text:"Keep this transaction";enabled:!workflow.busy
                            onClicked:{let args=Object.assign({},reviewPending,{survivor:modelData});reviewSurvivor.close();if(args.batchIntent)setReviewBatch(args);else {if(currentPage==="ledger")captureLedgerView("review");workflow.command("review_answer",args)}}}
                    }}
                }
            }
        }
        standardButtons:Dialog.Cancel
    }

    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#is-it-a-payment-between-accounts"
        id:ledgerTransferMerge;objectName:"ledgerTransferMerge";title:"Merge this payment?";modal:true;anchors.centerIn:parent;width:Math.min(window.width-64,640)
        contentItem:ColumnLayout {
            Label {objectName:"ledgerTransferMergeText";Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:(pendingTransferMerge||{}).rejectedMerge
                     ? "You previously chose Not this transfer for these postings. Merge links the two bank postings and removes the extra entries iSpentIt created for this payment."
                     : "These two rows are the same payment. Merge keeps the bank transaction in this account and removes the extra entry. The payment in "+((pendingTransferMerge||{}).otherAccount||"the other account")+" stays and is connected to it."}
            Repeater {
                model:(pendingTransferMerge||{}).postings||[]
                Label {required property string modelData;text:modelData;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
            }
        }
        footer:DialogButtonBox {
            Button {objectName:"cancelLedgerTransferMerge";text:"Cancel";enabled:!workflow.busy;DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:{pendingTransferMerge=null;ledgerTransferMerge.close()}}
            Button {objectName:"confirmLedgerTransferMerge";text:"Merge";enabled:!workflow.busy;DialogButtonBox.buttonRole:DialogButtonBox.AcceptRole;onClicked:confirmTransferMerge()}
        }
    }

    HelpDialog {
        helpTarget: "help:review-duplicates-transfers#when-the-amounts-differ"
        id:reviewDifference;objectName:"reviewDifference";title:"Link the matching amount";modal:true;anchors.centerIn:parent;width:Math.min(window.width-64,620)
        onOpened:reviewRemainderCategory.currentIndex=0
        property var preview:s.reviewLinkPreview||({})
        onPreviewChanged: {if(preview.common)open();else close()}
        onRejected:workflow.command("review_cancel_link")
        contentItem:ColumnLayout {
            Label {text:"Link "+(reviewDifference.preview.common||"")+" and categorise "+(reviewDifference.preview.remainder||"")+" as";wrapMode:Text.Wrap;Layout.fillWidth:true}
            UsableComboBox {id:reviewRemainderCategory;objectName:"reviewRemainderCategory";Layout.fillWidth:true;textRole:"path";model:[{id:"",path:"Uncategorized"}].concat((s.categories||[]).filter(function(c){return c.assignable}));Accessible.name:"Category for difference"}
            Label {text:errorDialog===reviewDifference?workflow.error:"";visible:text.length>0;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
        }
        footer:DialogButtonBox {
            Button {text:"Link";objectName:"reviewDifferenceYes";enabled:!workflow.busy;onClicked:{let args=Object.assign({},reviewDifference.preview.args,{splitDifference:true,category:reviewRemainderCategory.model[reviewRemainderCategory.currentIndex].id});workflow.command("review_answer",args)}}
            Button {text:"Cancel";objectName:"reviewDifferenceNo";enabled:!workflow.busy;onClicked:workflow.command("review_cancel_link")}
        }
    }
    ColumnLayout {
        anchors.fill:parent;anchors.margins:12;spacing:8
        RowLayout {
            visible:!!s.active
            Button {objectName:"sidebarToggle";text:sidebarVisible?"Hide sidebar":"Show sidebar";visible:!!s.active;onClicked:sidebarVisible=!sidebarVisible;Accessible.name:text+" (Ctrl+Shift+B)"}
            Button {objectName:"navigationBack";text:"Back";visible:!!s.active;enabled:!workflow.busy && navigationIndex>0;onClicked:traverseNavigation(-1)}
            Button {objectName:"navigationForward";text:"Forward";visible:!!s.active;enabled:!workflow.busy && navigationIndex+1<navigation.length;onClicked:traverseNavigation(1)}
            Button {objectName:"workspaceHelp";text:"Help";focusPolicy:Qt.TabFocus;onClicked:openContextHelp(screenHelpTarget())}
            Label {objectName:"workspaceTitle";textFormat:Text.PlainText;text:!s.active ? "Open or create a file" : currentPage==="ledger" ? s.name+" · "+s.currency : ({review:"Review",categories:"Categories",rules:"Rules",reports:"Reports",history:"Change history",settings:"Settings"})[currentPage] || "iSpentIt";font.pixelSize:20;elide:Text.ElideRight;Layout.fillWidth:true}
            ActivitySpinner {
                id:activityIndicator;objectName:"activityIndicator"
                running:workflow.busy
            }
        }
        Item {visible:!s.active && (startupPending || workflow.launchHeld || workflow.openingDocument);Layout.fillWidth:true;Layout.fillHeight:true
            ColumnLayout {anchors.centerIn:parent;spacing:24
                Image {source:"qrc:/ispentit/images/iSpentIt_light_1024.png";Layout.preferredWidth:256;Layout.preferredHeight:256;Layout.alignment:Qt.AlignHCenter;fillMode:Image.PreserveAspectFit}
                Label {text:"Where did my money go?";font.pixelSize:24;Layout.alignment:Qt.AlignHCenter}
                Button {objectName:"startupCancelOperation";text:"Cancel";Layout.alignment:Qt.AlignHCenter;visible:workflow.canCancel;enabled:!workflow.cancellationRequested;onClicked:workflow.requestCancel()}
            }
            Label {anchors.left:parent.left;anchors.right:parent.right;anchors.bottom:parent.bottom;height:40;verticalAlignment:Text.AlignVCenter;text:workflow.cancellationRequested?"Cancellation requested…":workflow.phase;textFormat:Text.PlainText;elide:Text.ElideRight}
        }
        UsableScrollView {
            id:welcomeScroll;objectName:"welcomeScreen";visible:!s.active && !startupPending && !workflow.launchHeld && !workflow.openingDocument;Layout.fillWidth:true;Layout.fillHeight:true;clip:true
            contentWidth:availableWidth
            ColumnLayout {
                width:Math.min(welcomeScroll.availableWidth-48,660);x:(welcomeScroll.availableWidth-width)/2
                spacing:18
                // Keep the logo responsive to system appearance changes.
                Item {Layout.preferredHeight:Math.max(28,Math.min(112,window.height*0.13));Layout.fillWidth:true}
                Image {
                    objectName: "welcomeLogo"
                    Layout.preferredWidth:128;Layout.preferredHeight:128;Layout.alignment:Qt.AlignHCenter
                    source: "qrc:/ispentit/images/iSpentIt_" + (Application.styleHints.colorScheme === Qt.Dark ? "dark" : "light") + "_256.png"
                    sourceSize.width:256;sourceSize.height:256;fillMode:Image.PreserveAspectFit
                    Accessible.ignored:true
                }
                Label {text:"iSpentIt™";font.pixelSize:36;font.bold:true;Layout.alignment:Qt.AlignHCenter}
                Label {text:"Where did my money go?";font.pixelSize:18;Layout.alignment:Qt.AlignHCenter}
                Item {Layout.preferredHeight:16}
                Label {text:"Choose your iSpentIt file";font.pixelSize:16;Layout.fillWidth:true}
                Label {
                    objectName:"pendingStatementNotice";Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                    visible:!settingUp && ((workflow.statementNotice||"").length>0 || (workflow.pendingStatement||"").length>0)
                    color:(workflow.statementNotice||"").length?theme.error:theme.text
                    text:(workflow.statementNotice||"").length ? workflow.statementNotice : (s.unlockRequired ? "After this file opens, iSpentIt will import "+workflow.pendingStatementName+"." : "Open or create a file. iSpentIt will then import "+workflow.pendingStatementName+".")
                    Accessible.name:text
                }
                NavigableTextField {id:location;objectName:"datasetPath";text:s.path || workflow.suggestedPath;Layout.fillWidth:true;placeholderText:"File path";Accessible.name:"File path"
                    enabled:!workflow.busy
                    onTextEdited:{unlockPassword.clear();if(!settingUp)probeTimer.restart()}
                    onAccepted:if(!settingUp)probeTimer.restart()
                }
                RowLayout {
                    spacing:12;enabled:!workflow.busy
                    Button {objectName:"browseDataset";text:"Browse…";onClicked:{openDialog.currentFolder=workflow.documentsFolder;openDialog.open()}}
                    Button {objectName:"welcomeHelp";text:"Help";focusPolicy:Qt.TabFocus;onClicked:openContextHelp("help:create-open-file")}
                    Button {objectName:"newDataset";text:"New file";onClicked:{settingUp=true;location.text=workflow.suggestedPath;accountName.text="iSpentIt";protection.checked=true;defaultCategories.checked=true;setupDateOverridden=false;password.clear();confirmation.clear();currency.currentIndex=workflow.currencies.indexOf("CAD");suggestSetupDate();workflow.command("prepare_create",{path:location.text})}}
                    Button {objectName:"openPublicDataset";text:"Open file";visible:!settingUp && s.path===location.text && !!s.canOpen && !s.unlockRequired;onClicked:openDataset()}
                }
                RowLayout {
                    visible:!settingUp && s.path===location.text && !!s.unlockRequired;Layout.fillWidth:true;enabled:!workflow.busy;spacing:12
                    NavigableTextField {id:unlockPassword;objectName:"unlockPassword";echoMode:TextInput.Password;placeholderText:"Password to open dataset";Layout.fillWidth:true;onAccepted:openDataset();Accessible.name:"Dataset password"}
                    Button {objectName:"openProtectedDataset";text:"Open file";onClicked:openDataset()}
                }
                Label {objectName:"welcomeError";text:errorDialog?"":workflow.error;visible:text.length>0;textFormat:Text.PlainText;color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true;Accessible.name:text}
                Button {objectName:"welcomeErrorHelp";text:"Help with this problem";focusPolicy:Qt.TabFocus;visible:!errorDialog && workflow.statusExplanation(workflow.error).length>0;onClicked:statusExplanationDialog.open()}
                GroupBox {
                    title:"Create a new dataset";visible:settingUp;Layout.fillWidth:true;enabled:!workflow.busy
                    ColumnLayout {
                        anchors.fill:parent;spacing:12
                        Button {text:"Browse new location…";onClicked:{createDialog.currentFolder=workflow.documentsFolder;createDialog.selectedFile=workflow.suggestedFile;createDialog.open()}}
                        Label {text:"Account name"}
                        NavigableTextField {id:accountName;objectName:"initialAccountName";text:"iSpentIt";placeholderText:"Account name";Layout.fillWidth:true;Accessible.name:"Account name"}
                        RowLayout {
                            Label {text:"Home / account currency"}
                            UsableComboBox {
                                id:currency;objectName:"setupCurrency"
                                model:workflow.currencies;currentIndex:workflow.currencies.indexOf("CAD")
                                typeAheadEnabled:true;Accessible.name:"Currency"
                                onActivated:suggestSetupDate()
                            }
                        }
                        DateFormatSelector {
                            id:setupDate;comboName:"setupDateFormat";customName:"customDateFormat";Layout.fillWidth:true
                            onEdited:setupDateOverridden=true
                        }
                        CheckBox {id:defaultCategories;objectName:"defaultCategories";text:"Use default categories";checked:true}
                        CheckBox {id:protection;objectName:"passwordProtection";text:"Password protection";checked:true}
                        NavigableTextField {id:password;objectName:"newDatasetPassword";echoMode:TextInput.Password;visible:protection.checked;placeholderText:"Password";Layout.fillWidth:true;Accessible.name:"New password"}
                        NavigableTextField {id:confirmation;objectName:"confirmDatasetPassword";echoMode:TextInput.Password;visible:protection.checked;placeholderText:"Confirm password";Layout.fillWidth:true;Accessible.name:"Confirm password"}
                        Label {textFormat:Text.PlainText;visible:protection.checked;text:"Keep your password safe. If you forget it, you cannot open this file or its backups.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Label {textFormat:Text.PlainText;visible:!protection.checked;text:"Anyone with this file or a backup can read your financial information.";wrapMode:Text.Wrap;Layout.fillWidth:true;color:theme.error}
                        Button {objectName:"createDataset";text:"Create file";enabled:currency.currentIndex>=0;onClicked:createDataset(false)}
                    }
                }
                Item {Layout.preferredHeight:32}
            }
        }
        SplitView {
            id:shell;objectName:"durableShell"
            visible:!!s.active;Layout.fillWidth:true;Layout.fillHeight:true
            orientation:Qt.Horizontal
            Pane {
                id:sidebar;objectName:"accountSidebar";visible:sidebarVisible
                SplitView.preferredWidth:200;SplitView.minimumWidth:140;SplitView.maximumWidth:Math.max(140,Math.min(360,shell.width*0.35))
                ColumnLayout {
                    anchors.fill:parent
                    RowLayout {
                        Layout.fillWidth:true;spacing:6
                        Label {text:"Accounts";font.bold:true;font.pixelSize:14;Layout.fillWidth:true;Layout.minimumWidth:0;elide:Text.ElideRight}
                        Button {objectName:"newAccount";text:"+ New Account";font.pixelSize:12;leftPadding:6;rightPadding:6;topPadding:4;bottomPadding:4;Layout.preferredWidth:implicitContentWidth+12;Layout.preferredHeight:28;visible:!addingAccount;enabled:!workflow.busy && !!s.nextAccountId;onClicked:guard(function(){accountCreationId=s.nextAccountId;accountCreationDate=workflow.todayDisplay();newAccountName.clear();addingAccount=true;Qt.callLater(function(){newAccountName.forceActiveFocus();revealAccountEntry()})})}
                    }
                    SplitView {
                        orientation:Qt.Vertical;Layout.fillWidth:true;Layout.fillHeight:true
                        UsableScrollView {
                        id:accountScroll;objectName:"accountScroll";SplitView.fillHeight:true;SplitView.minimumHeight:120;contentWidth:availableWidth;clip:true
                        ColumnLayout {
                            id:accountRows;width:accountScroll.availableWidth
                            Rectangle {
                                parent:window.contentItem;z:1001
                                x:accountDropPoint.x;y:accountDropPoint.y-1.5
                                width:accountScroll.availableWidth;height:3
                                color:theme.focus;radius:1.5
                                visible:accountDragRow!==null && accountDropIndex>=0
                                objectName:"accountDropIndicator"
                            }
                            Repeater {
                                id:accountRepeater;objectName:"accountRepeater";model:s.sidebarAccounts||s.accounts||[]
                                onModelChanged:cancelAccountDrag()
                                Item {
                                    id:accountRow;required property var modelData
                                    objectName:"accountRow_"+modelData.id
                                    Layout.fillWidth:true;implicitHeight:accountRowContents.implicitHeight
                                    opacity:accountDragRow===accountRow?0.35:1
                                    ColumnLayout {
                                    id:accountRowContents;width:parent.width;spacing:0
                                    Button {
                                        id:accountRowButton
                                        objectName:modelData.id===s.accountId?"accountNavigation":"accountNavigation_"+modelData.id
                                        Layout.fillWidth:true;text:modelData.name;enabled:!workflow.busy
                                        highlighted:modelData.id===s.accountId && currentPage==="ledger"
                                        background:Rectangle {
                                            implicitWidth:100;implicitHeight:40
                                            color:accountNameColor(parent, modelData)
                                            border.width:parent.visualFocus?2:0;border.color:theme.focus
                                        }
                                        contentItem:Label {text:parent.text;color:parent.enabled?theme.text:theme.disabled;textFormat:Text.PlainText;elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter}
                                        Accessible.name:accountAccessibleName(modelData, false)
                                        ToolTip.visible:hovered && unacceptedPhrase(modelData).length>0
                                        ToolTip.text:unacceptedPhrase(modelData)
                                        onClicked:chooseAccount(modelData.id)
                                        Keys.onMenuPressed:openAccountMenu(modelData.id,this,0,height)
                                        Keys.onPressed:function(event) {if(event.key===Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)){openAccountMenu(modelData.id,this,0,height);event.accepted=true}}
                                    }
                                    Label {
                                        objectName:"accountBalance_"+modelData.id
                                        Layout.fillWidth:true;Layout.minimumHeight:28;text:sidebarBalanceText(modelData)
                                        topPadding:2;bottomPadding:2;leftPadding:4;rightPadding:4
                                        wrapMode:Text.Wrap;textFormat:Text.PlainText;color:theme.text
                                        Accessible.name:text
                                    }
                                    }
                                    DropArea {
                                        objectName:"accountStatementDrop_"+modelData.id;anchors.fill:parent;z:-1;keys:["text/uri-list"]
                                        property string statementAccount:modelData.id
                                        onDropped:function(drop){acceptStatementDrop(drop,modelData.id)}
                                    }
                                    MouseArea {
                                        anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton
                                        enabled:!workflow.busy;preventStealing:true
                                        property point startPoint
                                        property bool dragged:false
                                        cursorShape:accountDragRow===accountRow?Qt.ClosedHandCursor:Qt.ArrowCursor
                                        onPressed:function(mouse){startPoint=mapToItem(window.contentItem,mouse.x,mouse.y);dragged=false}
                                        onPositionChanged:function(mouse){
                                            if(!(pressedButtons & Qt.LeftButton))return
                                            const point=mapToItem(window.contentItem,mouse.x,mouse.y)
                                            if(!dragged && Math.hypot(point.x-startPoint.x,point.y-startPoint.y)>=Qt.styleHints.startDragDistance){
                                                dragged=true;accountDragOffset=accountRow.mapFromItem(window.contentItem,startPoint.x,startPoint.y);accountDragRow=accountRow
                                            }
                                            if(accountDragRow===accountRow)moveAccountDrag(point)
                                        }
                                        onReleased:function(mouse){if(dragged)finishAccountDrag()}
                                        onCanceled:cancelAccountDrag()
                                        onClicked:function(mouse){
                                            if(dragged)return
                                            if(mouse.button===Qt.RightButton)openAccountMenu(modelData.id,accountRow,mouse.x,mouse.y)
                                            else {accountRowButton.forceActiveFocus();chooseAccount(modelData.id)}
                                        }
                                    }
                                }
                            }
                            NavigableTextField {
                                id:newAccountName;objectName:"newAccountName";visible:addingAccount;Layout.fillWidth:true;enabled:!workflow.busy
                                placeholderText:"Account name · Enter";Accessible.name:"New account name"
                                onAccepted:if(text.length>0)workflow.command("create_account",{id:accountCreationId,name:text,currency:s.homeCurrency,date:accountCreationDate})
                                Keys.onEscapePressed:addingAccount=false
                            }
                            Button {text:"Cancel";visible:addingAccount;enabled:!workflow.busy;onClicked:addingAccount=false}
                            Label {text:"Archived";font.bold:true;visible:(s.archivedAccounts||[]).length>0}
                            Repeater {
                                id:archivedAccountRepeater;objectName:"archivedAccountRepeater";model:s.archivedAccounts||[]
                                Item {
                                    id:archivedRow
                                    required property var modelData
                                    Layout.fillWidth:true;implicitHeight:archivedContents.implicitHeight
                                    ColumnLayout {
                                    id:archivedContents;width:parent.width;spacing:0
                                    Button {
                                        objectName:"archivedAccount_"+modelData.id
                                        Layout.fillWidth:true;text:modelData.name;enabled:!workflow.busy
                                        highlighted:modelData.id===s.accountId
                                        background:Rectangle {
                                            implicitWidth:100;implicitHeight:40
                                            color:accountNameColor(parent, modelData)
                                            border.width:parent.visualFocus?2:0;border.color:theme.focus
                                        }
                                        contentItem:Label {text:parent.text;color:parent.enabled?theme.text:theme.disabled;textFormat:Text.PlainText;elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter}
                                        Accessible.name:accountAccessibleName(modelData, true)
                                        ToolTip.visible:hovered && unacceptedPhrase(modelData).length>0
                                        ToolTip.text:unacceptedPhrase(modelData)
                                        onClicked:chooseAccount(modelData.id)
                                        Keys.onMenuPressed:openAccountMenu(modelData.id,this,0,height)
                                        Keys.onPressed:function(event) {if(event.key===Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)){openAccountMenu(modelData.id,this,0,height);event.accepted=true}}
                                        MouseArea {
                                            anchors.fill:parent;acceptedButtons:Qt.RightButton
                                            onClicked:function(mouse){openAccountMenu(modelData.id,parent,mouse.x,mouse.y)}
                                        }
                                    }
                                    Label {
                                        objectName:"accountBalance_"+modelData.id
                                        Layout.fillWidth:true;Layout.minimumHeight:28;text:sidebarBalanceText(modelData)
                                        topPadding:2;bottomPadding:2;leftPadding:4;rightPadding:4
                                        wrapMode:Text.Wrap;textFormat:Text.PlainText;color:theme.text
                                        Accessible.name:text
                                    }
                                    }
                                    DropArea {
                                        objectName:"accountStatementDrop_"+modelData.id;anchors.fill:parent;z:-1;keys:["text/uri-list"]
                                        property string statementAccount:modelData.id
                                        onDropped:function(drop){acceptStatementDrop(drop,modelData.id)}
                                    }
                                }
                            }
                        }
                        }

                    }
                    Button {objectName:"importStatement";text:"Import…";Layout.fillWidth:true;enabled:!workflow.busy;onClicked:guard(function(){importTarget="";importDialog.open()})}
                    Button {text:"Import categories…";Layout.fillWidth:true;visible:(s.importCategoryDecisions||[]).length>0;enabled:!workflow.busy;onClicked:showImportCategories()}
                    Button {objectName:"reviewNavigation";text:reviewCountText();Accessible.name:reviewCountAccessibleName();Layout.fillWidth:true;enabled:!workflow.busy;highlighted:currentPage==="review";onClicked:reviewSheet.open()}
                    Button {objectName:"categoryNavigation";text:"Categories";Layout.fillWidth:true;visible:!!s.categoriesSupported;enabled:!workflow.busy;onClicked:guard(function(){navigate("categories");workflow.command("category_list")})}
                    Button {objectName:"rulesNavigation";text:"Rules";Layout.fillWidth:true;visible:!!s.active;enabled:!workflow.busy;highlighted:currentPage==="rules";onClicked:guard(function(){navigate("rules");if(s.rulesSupported && !rulesDirty)workflow.command("rules_load")})}
                    Button {objectName:"reportsNavigation";text:"Reports";Layout.fillWidth:true;enabled:!workflow.busy;highlighted:currentPage==="reports";onClicked:guard(function(){navigate("reports");if(!reportsWorkspace.dirty)workflow.command("report_load")})}
                    Button {objectName:"historyNavigation";text:"Change history";Layout.fillWidth:true;visible:!!s.committedChangesSupported;enabled:!workflow.busy;onClicked:guard(function(){navigate("history");workflow.command("history")})}
                    Button {objectName:"sidebarSettings";text:"Settings";Layout.fillWidth:true;enabled:!workflow.busy;highlighted:currentPage==="settings";onClicked:navigate("settings")}
                }
            }
            Item {
                SplitView.fillWidth:true
                Rectangle {
                    id:workspaceStatus;objectName:"workspaceStatus";anchors.left:parent.left;anchors.right:parent.right;anchors.bottom:parent.bottom;height:40
                    color:palette.window
                    Rectangle {anchors.top:parent.top;width:parent.width;height:1;color:palette.mid}
                    RowLayout {anchors.fill:parent;anchors.margins:4
                        Label {id:workspaceStatusText;objectName:"operationPhase";Layout.fillWidth:true;Layout.minimumWidth:0
                            textFormat:Text.PlainText;elide:Text.ElideRight
                            text:workflow.busy?(workflow.cancellationRequested?"Cancellation requested…":workflow.phase):(workflow.error?(errorDialog?"":workflow.error):(currentPage==="rules" && ruleValidationError?ruleValidationError:currentPage==="reports" && reportsWorkspace.feedback?reportsWorkspace.feedback:workspaceFeedback))
                            color:!workflow.busy && ((workflow.error && !errorDialog) || (!workflow.error && (currentPage==="rules" && ruleValidationError || currentPage==="reports" && reportsWorkspace.feedback)))?theme.error:palette.windowText
                            Accessible.name:text;onTextChanged:function(text){if(text.length)Accessible.announce(text)}
                            ToolTip.visible:statusHover.hovered && truncated;ToolTip.text:text
                            HoverHandler {id:statusHover}
                        }
                        Label {objectName:"ledgerSelectionCount";visible:currentPage==="ledger" || window.reportLedger;text:"Selected: "+(s.selectionCount||0);textFormat:Text.PlainText;Accessible.name:text}
                        Button {objectName:"cancelOperation";text:"Cancel";visible:workflow.busy && workflow.canCancel;enabled:!workflow.cancellationRequested;onClicked:workflow.requestCancel()}
                        Button {objectName:"statusHelp";text:"Help with this problem";focusPolicy:Qt.TabFocus;visible:!workflow.busy && !!workflow.error && !errorDialog && workflow.statusExplanation(workflow.error).length>0;onClicked:statusExplanationDialog.open()}
                        Button {objectName:"statusDetailsButton";text:"Status";visible:!workflow.busy && !!workflow.error && !errorDialog;onClicked:statusDetails.open()}
                    }
                }
                Item {
                    id:workspaceBody
                    anchors.left:parent.left;anchors.right:parent.right;anchors.top:parent.top;anchors.bottom:workspaceStatus.top;anchors.bottomMargin:4
                    DropArea {
                        objectName:"ledgerStatementDrop";anchors.fill:parent;z:-1;keys:["text/uri-list"]
                        visible:currentPage==="ledger" && !window.reportLedger
                        onDropped:function(drop){acceptStatementDrop(drop,ledgerStatementAccount)}
                    }
                Item {
        id:reviewSheet;objectName:"reviewSheet";anchors.fill:parent;visible:currentPage==="review"
        property string title:reviewCountText()
        function open(){navigate("review");if(currentPage==="review" && s.reviewReady===false && !workflow.busy)workflow.command("review_load");reviewQuestions.forceActiveFocus()}
        function close(){reviewBatch=({});reviewRowChoices=({});reviewLinkChoices=({});reviewLinkHolds=({});navigate("ledger")}
        ColumnLayout {anchors.fill:parent;spacing:4
        ColumnLayout {
            Layout.fillWidth:true
            GridLayout {Layout.fillWidth:true;Layout.margins:12;columns:width>800?2:1
                Label {text:reviewSheet.title;font.pixelSize:20;Layout.fillWidth:true;Accessible.name:reviewCountAccessibleName()}
                Flow {Layout.fillWidth:true;Layout.minimumWidth:0;Layout.preferredHeight:childrenRect.height;spacing:6;layoutDirection:Qt.RightToLeft
                    Button {objectName:"chooseImportUndo";text:"Undo import…";visible:(s.undoableImports||[]).length>0;enabled:!workflow.busy;onClicked:guard(openImportUndoPicker)}
                    RowLayout {spacing:6;visible:hasReviewSelection
                        Button {objectName:"applyReviewDecisions";text:"Apply decisions";visible:stagedReviewGroups.length>0;enabled:!workflow.busy
                            Accessible.name:"Apply selected Review decisions. Undo reverses them together."
                            onClicked:applyReviewDecisions()}
                        Button {objectName:"clearReviewSelection";text:"Clear selection";enabled:!workflow.busy
                            onClicked:clearReviewSelection()}
                    }
                    Label {objectName:"reviewDecisionSummary";text:reviewDecisionSummary(stagedReviewGroups);visible:stagedReviewGroups.length>0;textFormat:Text.PlainText}
                }
            }
        }

        UsableScrollView {id:repairScroll;Layout.fillWidth:true;Layout.preferredHeight:Math.min(150,repairControls.implicitHeight);visible:repairControls.implicitHeight>0;enabled:!workflow.busy;contentWidth:availableWidth
            ColumnLayout {id:repairControls;width:repairScroll.availableWidth
                Label {visible:!!s.pending && !!s.pending.diagnostics;text:s.pending?s.pending.diagnostics||"":"";Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText}
            Label {objectName:"singleRepairProgress";visible:!!s.pending && !s.importGroup && (s.pending.repairs>0 || s.pending.unsupported>0);Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:s.pending?"Repairs: "+s.pending.repairsDone+" / "+s.pending.repairs+" records ("+s.pending.amountRepairs+" need amount repair). Unsupported records/sections: "+s.pending.unsupported+". "+(s.pendingProtected?"Transfers with an accepted transaction in the other account cannot be discarded.":"Use the account menu to discard new transactions."):""}
            Label {objectName:"groupRepairProgress";visible:!!s.importGroup && (s.importGroup.repairs>s.importGroup.done || s.importGroup.blocked>0);Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText
                text:s.importGroup?"Whole import repairs: "+s.importGroup.done+" / "+s.importGroup.repairs+" records ("+s.importGroup.amountRepairs+" need amount repair). Unsupported records/sections: "+s.importGroup.blocked+".":""}
            Label {text:"Import problems";font.bold:true;visible:reviewProblems().length>0 || (s.importFailures||0)>0}
            Repeater {model:reviewProblems()
                delegate:RowLayout {required property var modelData;Layout.fillWidth:true
                    Label {Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText;text:window.reviewAccountName(modelData.account)+" · "+modelData.reason+(modelData.overridable?" — Can accept anyway":" — Must be fixed before accepting")}
                    Button {
                        text:modelData.actionLabel
                        visible:!!modelData.issueAction && s.reviewReady!==false
                        enabled:reviewIssueEnabled(modelData)
                        onClicked:openReviewIssue(modelData)
                    }
                }
            }
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;visible:(s.importFailures||0)>0;text:(s.importFailures||0)===1?"1 import problem will remain after accepting. Check the actions below.":s.importFailures+" import problems will remain after accepting. Check the actions below."}
            Button {objectName:"resolveMappedTransfers";text:"Set up imported transfers…";visible:!!s.importGroup && s.importGroup.unresolvedTransfers>0;enabled:!s.readOnly && !processingIncomplete && !workflow.busy;onClicked:mappedTransferConfirm.open()}

            }
        }
        GridLayout {
            Layout.fillWidth:true;columns:2;visible:(s.reviewQuestions||[]).some(q=>q.kind==="same")
            Label {text:"Possible duplicates";font.bold:true;Layout.fillWidth:true}
            Button {objectName:"selectAllMerges";text:"Select all merges";visible:selectableMerges().length>0;enabled:!workflow.busy;onClicked:{for(let item of selectableMerges())selectReviewGroup(item.question,item.rows)}}
        }
        RowLayout {
            Layout.leftMargin:12;Layout.rightMargin:12;Layout.fillWidth:true
            visible:waitingTransferAccounts.length>0
            Label {text:"Unmatched transfers in"}
            UsableComboBox {
                id:waitingTransferAccount;objectName:"waitingTransferAccount"
                model:waitingTransferAccounts;textRole:"name";valueRole:"id";enabled:!workflow.busy
                Layout.maximumWidth:260;Accessible.name:"Account for unmatched transfers"
            }
            Button {
                objectName:"selectWaitingTransfers"
                readonly property var questions: (s.reviewQuestions||[]).filter(q=>q.waitingAccount && q.waitingAccount===waitingTransferAccount.currentValue)
                readonly property bool allSelected: questions.length>0 && questions.every(q=>(reviewLinkChoices[q.key]||{}).action==="accept_missing")
                text:allSelected?"Deselect all":"Select all"
                enabled:!workflow.busy && questions.length>0
                onClicked:selectWaitingTransfers(questions,!allSelected)
            }
            Item {Layout.fillWidth:true}
        }
        Item {Layout.fillWidth:true;Layout.preferredHeight:visible?30:0;visible:reviewQuestions.count>0;clip:true
            RowLayout {x:-reviewQuestions.contentX;
                width:reviewQuestions.contentWidth-24;height:30
                Item {Layout.preferredWidth:32}
                Label {text:"Status";font.bold:true;Layout.preferredWidth:65}
                Label {text:"Date";font.bold:true;Layout.preferredWidth:95}
                Label {text:"Account";font.bold:true;Layout.preferredWidth:105}
                Label {text:"Payee";font.bold:true;Layout.fillWidth:true;Layout.minimumWidth:100}
                Label {text:"Category / splits";font.bold:true;Layout.preferredWidth:145}
                Label {text:"Withdrawal";font.bold:true;Layout.preferredWidth:100;horizontalAlignment:Text.AlignRight}
                Label {text:"Deposit";font.bold:true;Layout.preferredWidth:100;horizontalAlignment:Text.AlignRight}
                Label {text:"";Layout.preferredWidth:40}
                Item {Layout.preferredWidth:160}
                Item {Layout.preferredWidth:100}
            }
        }
        ListView {
            Layout.fillWidth:true;Layout.fillHeight:true
            id:reviewQuestions;objectName:"reviewQuestions";
            activeFocusOnTab:true;Accessible.role:Accessible.List;Accessible.name:"Review questions"
            Keys.onPressed:function(event){
                if(event.key===Qt.Key_Up || event.key===Qt.Key_Down){currentIndex=Math.max(0,Math.min(count-1,currentIndex+(event.key===Qt.Key_Down?1:-1)));positionViewAtIndex(currentIndex,ListView.Contain);event.accepted=true}
                else if((event.key===Qt.Key_Return || event.key===Qt.Key_Enter) && currentItem && !workflow.busy){
                    const question=currentItem.modelData
                    if(question.issueAction)openReviewIssue(question)
                    else if(question.rows.length)inspectReviewTransaction(question.rows[0])
                    event.accepted=true
                }
            }
            clip:true;spacing:4;contentWidth:count>0?Math.max(width,1000):width;model:orderedReviewQuestions()
            onModelChanged:{reviewViewRestoring=true;Qt.callLater(function(){restoreReviewView();reviewViewRestoring=false})}
            onMovementEnded:captureReviewView()
    Shortcut {objectName:"reviewUndoShortcut";
        sequences:[StandardKey.Undo]
        enabled:reviewSheet.visible && !actionUndoConfirm.visible && !acceptanceDialog.visible && !mappedTransferConfirm.visible && !importUndoPicker.visible && !importUndoConfirm.visible && !reviewDifference.visible && !reviewSurvivor.visible && !reviewSourceDialog.visible && !!s.canUndoAction && !workflow.busy && !(window.activeFocusItem && typeof window.activeFocusItem.undo === "function")
        onActivated:undoEdit()
    }
            ScrollBar.vertical:UsableScrollBar {}
            ScrollBar.horizontal:UsableScrollBar {}
            Label {anchors.centerIn:parent;visible:reviewQuestions.count===0 && (s.reviewReady===false || reviewProblems().length>0 || (s.importFailures||0)>0 || (!!s.importGroup && s.importGroup.unresolvedTransfers>0 && missingDestinationWarningRows.length===0) || missingDestinationWarningRows.length===0);text:s.reviewReady===false?"Checking for possible duplicates…":reviewProblems().length>0 || (s.importFailures||0)>0 || (!!s.importGroup && s.importGroup.unresolvedTransfers>0 && missingDestinationWarningRows.length===0)?"Review the import problems above.":"Nothing needs review."}
            delegate:Item {
                id:questionCard;required property var modelData;required property int index;width:reviewQuestions.contentWidth-24;height:questionContent.implicitHeight
                property var chosen: reviewRowChoices[modelData.key]||[]
                readonly property var mergeRows: modelData.rows.length===2?modelData.rows:chosen
                readonly property int counterpart: linkChoiceIndex(modelData)
                property string leftAllocation: ""
                property string rightAllocation: ""
                function resetLinkAllocations() {
                    const row=counterpart>=1 && counterpart<modelData.rows.length?modelData.rows[counterpart]:null
                    const choice=reviewLinkChoices[modelData.key]
                    leftAllocation=choice && choice.action==="link"?choice.left:row?(row.suggestedLeftAllocation||""):""
                    rightAllocation=choice && choice.action==="link"?choice.right:row?(row.suggestedRightAllocation||""):""
                }
                onCounterpartChanged:resetLinkAllocations()
                onModelDataChanged:resetLinkAllocations()
                Rectangle {anchors.fill:parent;color:questionCard.index%2?theme.alternate:theme.surface}
                function toggle(row, checked){let values=chosen.slice();if(checked)values.push(row);else values=values.filter(function(v){return v.key!==row.key});let choices=Object.assign({},reviewRowChoices);choices[modelData.key]=values;reviewRowChoices=choices;let groups=Object.assign({},reviewBatch);delete groups[modelData.key];reviewBatch=groups}
                ColumnLayout {id:questionContent;width:parent.width;spacing:4
                Rectangle {Layout.fillWidth:true;Layout.preferredHeight:2;color:theme.border}
                Item {Layout.preferredHeight:6}
                Label {text:questionCard.modelData.kind==="same"?"Possible duplicates":questionCard.modelData.kind==="link"?"Possible transfers":questionCard.modelData.kind==="notice"?"Import warnings":"Import problems";visible:questionCard.modelData.kind!=="same" && (questionCard.index===0 || orderedReviewQuestions()[questionCard.index-1].kind!==questionCard.modelData.kind);font.bold:true;font.pixelSize:16;Layout.fillWidth:true}
                Label {text:questionCard.modelData.accountName||"Import problems";font.bold:true;Layout.fillWidth:true}
                RowLayout {
                    Layout.fillWidth:true
                    CheckBox {objectName:"reviewGroupSelect_"+questionCard.index;text:reviewBatch[questionCard.modelData.key]?"Selected match "+(Object.keys(reviewBatch).indexOf(questionCard.modelData.key)+1):"Include match";visible:questionCard.modelData.kind==="same" && questionCard.modelData.rows.length===2
                        checked:!!reviewBatch[questionCard.modelData.key]
                        enabled:!workflow.busy && (questionCard.modelData.rows.length===2 || questionCard.chosen.length>=2)
                        onClicked:{
                            selectReviewGroup(questionCard.modelData,questionCard.modelData.rows.length===2?questionCard.modelData.rows:questionCard.chosen)
                            // A click can open a survivor choice without staging a group.
                            checked=Qt.binding(function(){return !!reviewBatch[questionCard.modelData.key]})
                        }
                        ToolTip.visible:hovered;ToolTip.text:"Choose at least two transaction rows in an ambiguous group before including the match."
                    }
                    Label {text:questionCard.modelData.reason;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
                    Button {text:reviewMergeLabel(questionCard.modelData.kind,questionCard.modelData.rows,questionCard.chosen);objectName:"reviewYes";visible:questionCard.modelData.kind!=="correction" && questionCard.modelData.rows.length>1;enabled:!workflow.busy && (questionCard.modelData.kind==="same"?questionCard.mergeRows.length>=2:questionCard.counterpart>=1);onClicked:{
                        if(questionCard.modelData.kind==="same")answerReview(questionCard.modelData,"merge",questionCard.mergeRows)
                        else {reviewScrollPosition=reviewQuestions.contentY;workflow.command("review_link_preview",{question:questionCard.modelData.key,generation:s.reviewGeneration,answer:"link",onlyThisPair:true,selected:[questionCard.modelData.rows[0],questionCard.modelData.rows[questionCard.counterpart]],leftAllocation:questionCard.leftAllocation,rightAllocation:questionCard.rightAllocation})}
                    }}
                    Button {text:questionCard.modelData.kind==="same"?"Keep separate":"Not this transfer";objectName:"reviewNo";visible:questionCard.modelData.kind!=="correction" && questionCard.modelData.rows.length>1;enabled:!workflow.busy;onClicked:answerReview(questionCard.modelData,questionCard.modelData.kind==="same"?"separate":"not_linked",[])}
                    Button {objectName:"reviewShowLedger";text:"Show in ledger";visible:questionCard.modelData.kind==="same";enabled:!workflow.busy;onClicked:showDuplicateInLedger(questionCard.modelData.rows.find(row=>!row.committed)||questionCard.modelData.rows[0])}
                    CheckBox {
                        text:"Accept without bank match";objectName:"acceptMissingMatch"
                        visible:!!questionCard.modelData.waitingAccount;enabled:!workflow.busy
                        checked:(reviewLinkChoices[questionCard.modelData.key]||{}).action==="accept_missing"
                        onClicked:selectWaitingTransfers([questionCard.modelData],checked)
                    }
                    Button {
                        objectName:"reviewIssue_"+questionCard.modelData.issueAction
                        text:questionCard.modelData.actionLabel
                        visible:!!questionCard.modelData.issueAction && questionCard.modelData.kind!=="notice"
                        enabled:reviewIssueEnabled(questionCard.modelData)
                        onClicked:openReviewIssue(questionCard.modelData)
                    }
                }
                RowLayout {
                    visible:questionCard.modelData.kind==="link" && questionCard.modelData.rows.length>1
                    Label {Layout.fillWidth:true;wrapMode:Text.Wrap;text:{
                        const choice=reviewLinkChoices[questionCard.modelData.key]
                        if(!choice || choice.action==="undecided")return "No pending decision"
                        if(choice.action==="changed")return "This pending decision changed. Choose again before applying it."
                        if(choice.action==="not_linked")return "Pending: Not this transfer"
                        return choice.left && choice.right && !choice.requiresImmediate?(choice.auto?"Pending: Link (suggested)":"Pending: Link") : "Choose the splits or amount difference with Link before saving."
                    }}
                    Button {text:"Mark not a transfer";enabled:!workflow.busy;onClicked:stageTransferDecision(questionCard.modelData,"not_linked")}
                    Button {text:"Decide later";enabled:!workflow.busy;onClicked:stageTransferDecision(questionCard.modelData,"undecided")}
                }
                Label {
                    visible:!!questionCard.modelData.waitingAccount && (reviewLinkChoices[questionCard.modelData.key]||{}).action==="changed"
                    text:"This pending decision changed. Choose again before applying it."
                    wrapMode:Text.Wrap;Layout.fillWidth:true
                }
                Repeater {model:questionCard.modelData.rows;delegate:ColumnLayout {
                    id:reviewRow;required property var modelData;required property int index;Layout.fillWidth:true
                    property bool showSplits:false
                    Item {Layout.preferredHeight:0;Layout.preferredWidth:0;z:-1;Rectangle {width:reviewRow.width;height:reviewRow.height;color:reviewRow.modelData.committed?(reviewRow.index%2?theme.rowAlternate:theme.row):(reviewRow.index%2?theme.draftAlternate:theme.draft)}}
                    RowLayout {
                        Layout.fillWidth:true
                        Item {Layout.preferredWidth:32;Layout.preferredHeight:36
                        CheckBox {objectName:"reviewRowSelect_"+reviewRow.index;anchors.centerIn:parent;enabled:!workflow.busy;checked:questionCard.chosen.some(row=>row.key===reviewRow.modelData.key);visible:questionCard.modelData.kind==="same" && questionCard.modelData.rows.length>2;onClicked:questionCard.toggle(reviewRow.modelData,checked);Accessible.name:"Select transaction "+reviewRow.modelData.payee}
                        CheckBox {anchors.centerIn:parent;enabled:!workflow.busy && reviewLinkAvailable(questionCard.modelData,reviewRow.index);opacity:enabled?1:0.35;objectName:"reviewLinkCandidate_"+reviewRow.index;visible:questionCard.modelData.kind==="link" && reviewRow.index>0;checked:questionCard.counterpart===reviewRow.index;Accessible.name:"Link to "+reviewRow.modelData.accountName+" "+reviewRow.modelData.payee;onClicked:{selectReviewLink(questionCard.modelData.key,reviewRow.index);checked=Qt.binding(function(){return questionCard.counterpart===reviewRow.index})}}
                        }
                        Label {text:reviewRow.modelData.committed?"Accepted":"New";Layout.preferredWidth:65}
                        Label {text:reviewRow.modelData.date;Layout.preferredWidth:95;textFormat:Text.PlainText}
                        Label {text:reviewRow.modelData.accountName;Layout.preferredWidth:105;elide:Text.ElideRight;textFormat:Text.PlainText}
                        Label {text:reviewRow.modelData.payee;Layout.fillWidth:true;Layout.minimumWidth:100;elide:Text.ElideRight;textFormat:Text.PlainText;MouseArea {anchors.fill:parent;onDoubleClicked:questionCard.modelData.issueAction==="inspect"?openReviewIssue(questionCard.modelData):inspectReviewTransaction(reviewRow.modelData)}}
                        Button {flat:true;text:reviewRow.modelData.splits.length>1?(reviewRow.showSplits?"▾ ":"▸ ")+reviewRow.modelData.splits.length+" splits":(reviewRow.modelData.splits[0]||{}).categoryDisplay||"Uncategorized";Layout.preferredWidth:145;onClicked:reviewRow.showSplits=!reviewRow.showSplits}
                        Label {text:reviewRow.modelData.withdrawal;Layout.preferredWidth:100;horizontalAlignment:Text.AlignRight;textFormat:Text.PlainText}
                        Label {text:reviewRow.modelData.deposit;Layout.preferredWidth:100;horizontalAlignment:Text.AlignRight;textFormat:Text.PlainText}
                        Label {text:reviewRow.modelData.currency;Layout.preferredWidth:40;textFormat:Text.PlainText}
                        Item {Layout.preferredWidth:160;Layout.preferredHeight:40
                        Button {anchors.fill:parent;objectName:"hideLinkSuggestions";text:"Hide suggestions…";ToolTip.text:"Hide transfer suggestions like this…";ToolTip.visible:hovered;visible:questionCard.modelData.kind==="link" && questionCard.modelData.rows.length>1;enabled:!workflow.busy;onClicked:openLinkExclusion(reviewRow.modelData,null)}
                        }
                        Button {
                            objectName:questionCard.modelData.kind==="notice"?"reviewPayeeInspect":"reviewRowInspect"
                            Layout.preferredWidth:100;text:"Inspect";enabled:!workflow.busy
                            visible:questionCard.modelData.kind!=="correction"
                            onClicked:questionCard.modelData.kind==="notice"?openReviewIssue(questionCard.modelData):inspectReviewTransaction(reviewRow.modelData)
                        }
                    }
                    Repeater {model:reviewRow.showSplits?reviewRow.modelData.splits:[];delegate:Label {required property var modelData;Layout.fillWidth:true;leftPadding:24;text:modelData.amount+" · "+modelData.categoryDisplay+" · "+modelData.memo;textFormat:Text.PlainText;wrapMode:Text.Wrap}}
                    Label {objectName:"reviewAmountDifference_"+reviewRow.index;visible:questionCard.modelData.kind==="link" && reviewRow.index>0 && !!reviewRow.modelData.amountsDiffer;text:"Amounts differ — review before linking";color:theme.warning;wrapMode:Text.Wrap;Layout.fillWidth:true}
                    Label {text:reviewRow.modelData.note||"";visible:text.length>0;wrapMode:Text.Wrap;textFormat:Text.PlainText;Layout.fillWidth:true;font.italic:true}
                    Label {text:reviewRow.modelData.memo||"";visible:reviewRow.showSplits && text.length>0;wrapMode:Text.Wrap;textFormat:Text.PlainText;Layout.fillWidth:true}
                    RowLayout {
                        visible:questionCard.modelData.kind==="link" && reviewRow.modelData.splits.length>1 && (reviewRow.index===0 || reviewRow.index===questionCard.counterpart)
                        Layout.fillWidth:true;Layout.leftMargin:40;Layout.bottomMargin:8
                        Label {text:"Split to link"}
                        UsableComboBox {
                            objectName:"reviewSplit_"+reviewRow.index
                            Layout.preferredWidth:360;Layout.maximumWidth:reviewRow.width-140
                            model:reviewRow.modelData.splits;textRole:"reviewLabel"
                            currentIndex:model.findIndex(part=>part.allocationId===(reviewRow.index===0?questionCard.leftAllocation:questionCard.rightAllocation))
                            displayText:currentIndex<0?"Select split":currentText
                            onActivated:function(index){
                                if(reviewRow.index===0)questionCard.leftAllocation=model[index].allocationId;else questionCard.rightAllocation=model[index].allocationId
                                const q=questionCard.modelData, row=q.rows[questionCard.counterpart]
                                const choice=reviewLinkChoices[q.key]
                                if(choice && choice.action==="link" && row) {
                                    const choices=Object.assign({},reviewLinkChoices)
                                    choices[q.key]=Object.assign({},choice,{left:questionCard.leftAllocation,right:questionCard.rightAllocation,
                                        requiresImmediate:questionCard.leftAllocation!==row.suggestedLeftAllocation || questionCard.rightAllocation!==row.suggestedRightAllocation})
                                    reviewLinkChoices=choices
                                }
                            }
                        }
                        Item {Layout.fillWidth:true}
                    }
                }}
                Item {Layout.preferredHeight:8}
                }
            }
        }
        UsableScrollView {id:missingDestinationScroll;Layout.fillWidth:true;visible:missingDestinationWarningRows.length>0;Layout.preferredHeight:Math.min(140,missingDestinationList.implicitHeight);contentWidth:availableWidth
            ColumnLayout {id:missingDestinationList;width:missingDestinationScroll.availableWidth
                Repeater {model:missingDestinationWarningRows
                    delegate:Button {
                        required property var modelData
                        required property int index
                        objectName:"missingDestinationLine_"+index
                        Layout.fillWidth:true
                        text:modelData.reason
                        Accessible.name:modelData.reason+". Open this transaction in the ledger."
                        onClicked:openMissingDestination(modelData)
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth:true;visible:(s.newTransactions||0)>0 || Object.keys(s.mergedRows||{}).length>0 || Object.keys(s.linkedRows||{}).length>0 || missingDestinationWarningRows.length>0
            Label {Layout.fillWidth:true;wrapMode:Text.Wrap;visible:(s.newTransactions||0)>0;text:(s.newTransactions||0)+((s.newTransactions||0)===1?" new transaction across all accounts":" new transactions across all accounts")+((s.importFailures||0)>0?" · "+s.importFailures+" import problems will remain":"")}
            Item {Layout.fillWidth:true;visible:(s.newTransactions||0)===0}
            Label {objectName:"missingDestinationWarnings";visible:missingDestinationWarningRows.length>0;text:"Warnings ["+missingDestinationWarningRows.length+"]";Accessible.name:missingDestinationWarningRows.length===1?"1 warning":missingDestinationWarningRows.length+" warnings"}
            Button {objectName:"commitImport";text:"Accept transactions";enabled:!workflow.busy && !s.readOnly;onClicked:guard(requestCommit)}
        }
    }
        }
                Item {
                    id:categoryPage;objectName:"categoryPage";anchors.fill:parent;visible:currentPage==="categories"
                    ColumnLayout {
                        anchors.fill:parent;spacing:8
                        Label {text:"Categories";font.pixelSize:20}
                        Label {text:"Use a colon for a subcategory, for example Auto: Gas makes Gas a sub-category of Auto";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        RowLayout {
                            ClearableSearchField {
                                id:catalogSearch;objectName:"catalogSearch";placeholderText:"Search categories";Layout.fillWidth:true;maximumLength:256;enabled:!categorySaving;onTextEdited:categoryReveal=""
                                onClearRequested:{categoryReveal="";clearSearch()}
                            }
                            CheckBox {id:showArchivedCategories;objectName:"showArchivedCategories";text:"Show archived";enabled:!categorySaving}
                        }
                        RowLayout {
                            Button {objectName:"newCategory";text:"New category";enabled:!workflow.busy && !categorySaving;onClicked:guard(newCategory)}
                            Item {Layout.preferredWidth:16}
                            Button {objectName:"categorySortAscending";text:"A–Z ↑";highlighted:categorySort==="ascending";enabled:!workflow.busy && !categorySaving;onClicked:sortCategories("ascending")}
                            Button {objectName:"categorySortDescending";text:"Z–A ↓";highlighted:categorySort==="descending";enabled:!workflow.busy && !categorySaving;onClicked:sortCategories("descending")}
                            Button {objectName:"categorySortAdded";text:"Order added";highlighted:categorySort==="added";enabled:!workflow.busy && !categorySaving;onClicked:sortCategories("added")}
                        }
                        RowLayout {
                            Label {text:"Income";Layout.preferredWidth:64;horizontalAlignment:Text.AlignHCenter}
                            Label {text:"Name";Layout.fillWidth:true}
                        }
                        Rectangle {objectName:"categoryListDivider";Layout.fillWidth:true;Layout.preferredHeight:1;color:theme.border}
                        ListView {
                            id:catalogList;objectName:"catalogList";Layout.fillWidth:true;Layout.fillHeight:true;clip:true;reuseItems:false
                            boundsBehavior:Flickable.StopAtBounds
                            model:categoryRows()
                            onModelChanged:window.revealCategorySelection()
                            ScrollBar.vertical:UsableScrollBar {id:catalogBar;objectName:"catalogScrollBar"}
                            delegate:Rectangle {
                                id:categoryRow
                                required property var modelData
                                required property int index
                                width:catalogList.width-catalogBar.width;height:30
                                color:categorySelection===modelData.id && !modelData.pending?theme.selection:index%2?theme.alternate:theme.surface
                                readonly property bool incomePending:categorySaving && categoryAction==="set_income" && categoryFormId===modelData.id
                                property bool editing:categoryAction==="create"?!!modelData.pending:categoryAction==="rename" && modelData.id===categoryFormId
                                function focusEditor(){inlineCategory.forceActiveFocus();inlineCategory.selectAll()}
                                Rectangle {anchors.bottom:parent.bottom;width:parent.width;height:1;color:theme.divider}
                                Label {anchors.fill:parent;anchors.leftMargin:72;anchors.rightMargin:categoryRow.incomePending?100:8;verticalAlignment:Text.AlignVCenter;horizontalAlignment:Text.AlignLeft;textFormat:Text.PlainText;elide:Text.ElideRight;color:theme.text;visible:!categoryRow.editing;text:modelData.path+(modelData.account?" [Account — edit in Accounts]"+(modelData.aliases?" · Aliases: "+modelData.aliases:""):"")+(modelData.deleted?" [Deleted]":modelData.archived?" [Archived]":"")}
                                MouseArea {
                                    anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton;enabled:!categoryRow.editing && !workflow.busy && !categorySaving
                                    onClicked:function(mouse){
                                        let c=categoryRow.modelData
                                        let pt=mapToItem(window.contentItem,mouse.x,mouse.y)
                                        guard(function(){categorySelection=c.id;if(mouse.button===Qt.RightButton){categoryMenuEntry=c;categoryContext.popup(pt.x,pt.y)}})
                                    }
                                }
                                CheckBox {
                                    objectName:"categoryIncome_"+modelData.id
                                    anchors.left:parent.left;anchors.leftMargin:16;anchors.verticalCenter:parent.verticalCenter
                                    visible:!modelData.account && !modelData.pending
                                    enabled:!s.readOnly && !workflow.busy && !categorySaving && !categoryRow.editing
                                    checkState:categoryRow.incomePending?Qt.PartiallyChecked:modelData.income?Qt.Checked:Qt.Unchecked
                                    Accessible.name:"Income: "+modelData.path+(categoryRow.incomePending?" — Saving":"")
                                    onClicked:{setCategoryIncome(modelData,!modelData.income);checkState=Qt.binding(function(){return categoryRow.incomePending?Qt.PartiallyChecked:categoryRow.modelData.income?Qt.Checked:Qt.Unchecked})}
                                }
                                Label {
                                    anchors.right:parent.right;anchors.rightMargin:8;anchors.verticalCenter:parent.verticalCenter
                                    visible:categoryRow.incomePending;text:"Saving…";color:theme.text
                                }
                                NavigableTextField {
                                    id:inlineCategory;objectName:categoryRow.editing?"categoryName":"";anchors.fill:parent;anchors.leftMargin:72;visible:categoryRow.editing;enabled:!categorySaving
                                    text:categoryRow.editing?categoryEditText:"";leftPadding:8;topPadding:2;bottomPadding:2;selectByMouse:true;Accessible.name:"Category name"
                                    onTextEdited:{categoryEditText=text}
                                    onAccepted:finishCategoryEdit()
                                    Keys.onEscapePressed:function(event){cancelCategoryEdit();event.accepted=true}
                                    onActiveFocusChanged:if(!activeFocus && categoryRow.editing && !categorySaving)Qt.callLater(function(){if(categoryRow.editing && !inlineCategory.activeFocus && !window.helpFocusSuspended)finishCategoryEdit()})
                                }
                            }
                        }
                    }
                }
                ReportsWorkspace {id:reportsWorkspace;anchors.fill:parent;workflow:window.workflowBackend;visible:currentPage==="reports"}
                UsableScrollView {
                    id:rulesPage;objectName:"rulesPage";anchors.fill:parent;visible:currentPage==="rules";contentWidth:availableWidth;enabled:!workflow.busy && !deleteRuleDialog.visible
                    ColumnLayout {
                        id:rulesColumn;width:rulesPage.availableWidth;spacing:8
                        readonly property int ruleListSpacing: 6
                        readonly property int ruleButtonVerticalInset: 3
                        component OrderButton: Button {
                            implicitWidth:implicitContentWidth+20
                            Layout.preferredWidth:implicitWidth;Layout.minimumWidth:implicitWidth;Layout.maximumWidth:implicitWidth
                            Layout.preferredHeight:implicitHeight-2*rulesColumn.ruleButtonVerticalInset
                            Layout.topMargin:rulesColumn.ruleButtonVerticalInset
                            Layout.bottomMargin:rulesColumn.ruleButtonVerticalInset
                        }
                        Label {id:ruleNumberMeasure;text:"0000";visible:false}
                        OrderButton {id:ruleUpMeasure;text:"Up";visible:false}
                        OrderButton {id:ruleDownMeasure;text:"Down";visible:false}
                        OrderButton {id:ruleMoveMeasure;text:"Move…";visible:false}
                        readonly property int ruleNumberWidth: Math.ceil(ruleNumberMeasure.implicitWidth)
                        readonly property int ruleOrderColumnWidth: ruleUpMeasure.implicitWidth+ruleDownMeasure.implicitWidth+ruleMoveMeasure.implicitWidth+2*ruleListSpacing
                        // Reserve the scrollbar and controls before distributing space to text.
                        readonly property int textWidth: rulesPage.availableWidth-32-ruleNumberWidth-ruleColumnEnabled.implicitWidth-ruleOrderColumnWidth-5*ruleListSpacing
                        readonly property bool compactRules: textWidth<260
                        readonly property int ruleNameColumnWidth: compactRules?Math.max(60,textWidth+2*ruleListSpacing):Math.min(240,Math.floor(textWidth*0.39))
                        readonly property int ruleTypeColumnWidth: compactRules?0:Math.min(180,Math.floor(textWidth*0.30))
                        readonly property int ruleCategoryColumnWidth: compactRules?0:Math.min(200,textWidth-ruleNameColumnWidth-ruleTypeColumnWidth)
                        Label {objectName:"rulesHeading";text:s.rulesSupported?"Rules ("+ruleModel.count+")":"Rules";font.pixelSize:20}
                        ColumnLayout {Layout.fillWidth:true;visible:!!s.rulesSupported
                        Label {objectName:"rulesEmpty";visible:ruleModel.count===0;text:(s.ruleTombstones||[]).length?"No active rules.":"No rules yet."}
                        ClearableSearchField {visible:ruleModel.count>0;id:ruleSearch;objectName:"ruleSearch";placeholderText:"Search rules";Layout.fillWidth:true;onClearRequested:clearSearch()}
                        RowLayout {
                            Button {objectName:"newRule";text:"New rule";visible:enabled || ruleLimitReached;enabled:canAddRule;onClicked:newRule()}
                            CheckBox {id:showRemovedRules;objectName:"showRemovedRules";visible:(s.ruleTombstones||[]).length>0;text:"Removed rules ("+(s.ruleTombstones||[]).length+")"}
                        }
                        Label {
                            objectName:"ruleLimitNotice"
                            visible:ruleLimitReached
                            text:"This file can hold up to "+ruleLimit.toLocaleString(Qt.locale(),"f",0)+" rules. Delete a rule before adding another."
                            Layout.fillWidth:true;wrapMode:Text.Wrap
                        }
                        RowLayout {
                            id:ruleListHeader;objectName:"ruleListHeader";visible:ruleModel.count>0
                            Layout.fillWidth:true;Layout.leftMargin:8;Layout.rightMargin:8;spacing:rulesColumn.ruleListSpacing
                            Label {objectName:"ruleColumnNumber";text:"#";font.bold:true;horizontalAlignment:Text.AlignRight;Layout.preferredWidth:rulesColumn.ruleNumberWidth;Layout.minimumWidth:rulesColumn.ruleNumberWidth;Layout.maximumWidth:rulesColumn.ruleNumberWidth}
                            Label {id:ruleColumnEnabled;objectName:"ruleColumnEnabled";text:"Enabled";font.bold:true;Layout.preferredWidth:implicitWidth;Layout.minimumWidth:implicitWidth;Layout.maximumWidth:implicitWidth}
                            Label {objectName:"ruleColumnName";text:"Name";font.bold:true;leftPadding:8;Layout.preferredWidth:rulesColumn.ruleNameColumnWidth;Layout.minimumWidth:rulesColumn.ruleNameColumnWidth;Layout.maximumWidth:rulesColumn.ruleNameColumnWidth}
                            Label {objectName:"ruleColumnType";visible:!rulesColumn.compactRules;text:"Type";font.bold:true;elide:Text.ElideRight;Layout.preferredWidth:rulesColumn.ruleTypeColumnWidth;Layout.minimumWidth:rulesColumn.ruleTypeColumnWidth;Layout.maximumWidth:rulesColumn.ruleTypeColumnWidth}
                            Label {objectName:"ruleColumnCategory";visible:!rulesColumn.compactRules;text:"Category";font.bold:true;elide:Text.ElideRight;Layout.preferredWidth:rulesColumn.ruleCategoryColumnWidth;Layout.minimumWidth:rulesColumn.ruleCategoryColumnWidth;Layout.maximumWidth:rulesColumn.ruleCategoryColumnWidth}
                            Label {objectName:"ruleColumnOrder";text:"Order";font.bold:true;Layout.preferredWidth:rulesColumn.ruleOrderColumnWidth;Layout.minimumWidth:rulesColumn.ruleOrderColumnWidth;Layout.maximumWidth:rulesColumn.ruleOrderColumnWidth}
                        }
                        Column {
                            id:ruleRows;Layout.fillWidth:true
                            Repeater {
                                id:ruleRepeater;model:ruleModel
                                Item {
                                    id:ruleEntry
                                    required property int index
                                    required property string label
                                    required property string scope
                                    required property string input
                                    required property string expression
                                    required property string payeeTemplate
                                    required property string memoTemplate
                                    required property string categoryId
                                    required property bool inheritParent
                                    required property bool ruleOn
                                    property bool changed: {let generation=ruleEditGeneration;return ruleChanged(index)}
                                    property bool isNew: {let generation=ruleEditGeneration;return index>=0 && index<ruleModel.count && !savedRule(ruleModel.get(index).id)}
                                    property bool deletedDraft: {let generation=ruleEditGeneration;return index>=0 && index<ruleModel.count && ruleModel.get(index).pendingDelete}
                                    objectName:"ruleRow_"+index
                                    visible:index===ruleIndex || ruleMatchesSearch(ruleEntry)
                                    width:rulesPage.availableWidth
                                    Rectangle {anchors.fill:parent;z:-1;color:ruleEntry.changed?theme.changed:"transparent";border.width:ruleIndex===ruleEntry.index?2:0;border.color:theme.focus}
                                    height:visible?ruleRowLayout.implicitHeight+(compactDetails.visible?compactDetails.implicitHeight+4:0):0
                                    enabled:true
                                    RowLayout {
                                    id:ruleRowLayout;anchors.left:parent.left;anchors.top:parent.top;anchors.leftMargin:8;spacing:rulesColumn.ruleListSpacing
                                    Label {
                                        objectName:"ruleNumber_"+index;text:String(index+1);horizontalAlignment:Text.AlignRight
                                        Layout.preferredWidth:rulesColumn.ruleNumberWidth;Layout.minimumWidth:rulesColumn.ruleNumberWidth;Layout.maximumWidth:rulesColumn.ruleNumberWidth
                                    }
                                    Item {
                                        implicitWidth:ruleColumnEnabled.implicitWidth;implicitHeight:ruleEnabledBox.implicitHeight
                                        Layout.preferredWidth:ruleColumnEnabled.implicitWidth;Layout.minimumWidth:ruleColumnEnabled.implicitWidth;Layout.maximumWidth:ruleColumnEnabled.implicitWidth
                                        CheckBox {id:ruleEnabledBox;objectName:"ruleEnabled_"+index;anchors.left:parent.left;anchors.verticalCenter:parent.verticalCenter;text:"";Accessible.name:"Enabled";enabled:!ruleEntry.deletedDraft;checked:ruleEntry.ruleOn;onClicked:toggleRule(index)}
                                    }
                                    // Keep the action name independent of transient draft/removal badges.
                                    // Qt otherwise posts a native accessibility NameChanged notification
                                    // for every status change (the path in the reported macOS EXC_GUARD).
                                    Button {
                                        id:openRuleButton;objectName:"openRule_"+index
                                        Accessible.name:label||"Unnamed rule"
                                        Accessible.description:ruleEntry.deletedDraft?"Removal pending; save to remove this rule.":ruleEntry.isNew?"New unsaved rule":ruleEntry.changed?"Unsaved changes":"Saved rule"
                                        text:(label||("Rule "+(index+1)))+(ruleEntry.isNew?" · New":ruleEntry.deletedDraft?" · Removal pending":ruleEntry.changed?" · Unsaved":"")
                                        highlighted:ruleIndex===index;onClicked:openRule(index);clip:true
                                        Layout.preferredWidth:rulesColumn.ruleNameColumnWidth;Layout.minimumWidth:rulesColumn.ruleNameColumnWidth;Layout.maximumWidth:rulesColumn.ruleNameColumnWidth
                                        Layout.preferredHeight:implicitHeight-2*rulesColumn.ruleButtonVerticalInset
                                        Layout.topMargin:rulesColumn.ruleButtonVerticalInset
                                        Layout.bottomMargin:rulesColumn.ruleButtonVerticalInset
                                        contentItem: Label {
                                            text:openRuleButton.text;font:openRuleButton.font;textFormat:Text.PlainText
                                            color:openRuleButton.highlighted?openRuleButton.palette.brightText:openRuleButton.palette.buttonText
                                            horizontalAlignment:Text.AlignLeft;verticalAlignment:Text.AlignVCenter;elide:Text.ElideRight
                                            Accessible.ignored:true
                                        }
                                    }
                                    Label {id:ruleTypeText;visible:!rulesColumn.compactRules;objectName:"ruleType_"+index;text:(scope==="split"?"Split":"Transaction")+" · "+(scope==="split" && input==="payee"?"Parent payee":input);textFormat:Text.PlainText;elide:Text.ElideRight;clip:true;Layout.preferredWidth:rulesColumn.ruleTypeColumnWidth;Layout.minimumWidth:rulesColumn.ruleTypeColumnWidth;Layout.maximumWidth:rulesColumn.ruleTypeColumnWidth}
                                    Label {id:ruleCategoryText;visible:!rulesColumn.compactRules;objectName:"ruleCategory_"+index;text:actionSummary(ruleEntry);textFormat:Text.PlainText;elide:Text.ElideRight;clip:true;Layout.preferredWidth:rulesColumn.ruleCategoryColumnWidth;Layout.minimumWidth:rulesColumn.ruleCategoryColumnWidth;Layout.maximumWidth:rulesColumn.ruleCategoryColumnWidth}
                                    OrderButton {
                                        id:moveUp;objectName:"moveRuleUp_"+index;text:"Up"
                                        visible:index>0 && !ruleEntry.deletedDraft;enabled:visible;onClicked:moveRule(index,index-1)
                                    }
                                    // A missing Up or Down keeps its width so the columns stay on the same edge.
                                    Item {objectName:"moveRuleUpSpacer_"+index;visible:!moveUp.visible;Layout.preferredWidth:moveUp.implicitWidth;Layout.minimumWidth:moveUp.implicitWidth;Layout.maximumWidth:moveUp.implicitWidth}
                                    OrderButton {
                                        id:moveDown;objectName:"moveRuleDown_"+index;text:"Down"
                                        visible:index<ruleModel.count-1 && !ruleEntry.deletedDraft;enabled:visible;onClicked:moveRule(index,index+1)
                                    }
                                    Item {objectName:"moveRuleDownSpacer_"+index;visible:!moveDown.visible;Layout.preferredWidth:moveDown.implicitWidth;Layout.minimumWidth:moveDown.implicitWidth;Layout.maximumWidth:moveDown.implicitWidth}
                                    OrderButton {
                                        objectName:"moveRuleTo_"+index;text:"Move…"
                                        enabled:ruleModel.count>1 && !ruleEntry.deletedDraft
                                        onClicked:moveRuleDialog.present(index)
                                    }
                                    }
                                    Label {
                                        id:compactDetails;visible:rulesColumn.compactRules
                                        anchors.top:ruleRowLayout.bottom;anchors.left:ruleRowLayout.left;anchors.right:ruleRowLayout.right
                                        text:ruleTypeText.text+" · "+ruleCategoryText.text;textFormat:Text.PlainText;elide:Text.ElideRight
                                    }
                                }
                            }
                        }
                        Column {
                            visible:showRemovedRules.visible && showRemovedRules.checked
                            Layout.fillWidth:true
                            Label {text:"Removed rules";font.bold:true}
                            Repeater {
                                model:s.ruleTombstones||[]
                                RowLayout {
                                    required property var modelData
                                    width:rulesPage.availableWidth
                                    Label {text:(modelData.label||"Unnamed rule")+" · "+(modelData.scope==="split"?"Split":"Transaction")+" / "+modelData.input+"\n"+modelData.expression+"\n"+actionSummary(modelData);Layout.fillWidth:true;wrapMode:Text.Wrap;textFormat:Text.PlainText}
                                    Button {objectName:"copyRemoved_"+modelData.id;text:"Copy into new rule";visible:enabled;enabled:canAddRule;onClicked:copyRemoved(modelData.id)}
                                }
                            }
                        }
                        ColumnLayout {
                            id:ruleEditor;objectName:"ruleEditor"
                            visible:ruleIndex>=0
                            Layout.fillWidth:true;Layout.topMargin:16
                            Label {objectName:"selectedRuleHeading";textFormat:Text.PlainText;text:rulePendingRemoval?'Remove “'+(ruleLabel.text||"Unnamed rule")+'”?':"Selected rule";font.bold:true}
                            Label {textFormat:Text.PlainText;visible:rulePendingRemoval;text:ruleExpression.text+"\n"+(ruleIndex>=0?actionSummary(ruleModel.get(ruleIndex)):"");wrapMode:Text.Wrap;Layout.fillWidth:true}
                            GridLayout {
                            visible:!rulePendingRemoval;Layout.fillWidth:true;columns:2;columnSpacing:12;rowSpacing:8
                            Label {text:"Rule name";Layout.alignment:Qt.AlignVCenter}
                            NavigableTextField {id:ruleLabel;objectName:"ruleLabel";placeholderText:"Rule name";Layout.fillWidth:true;onTextEdited:writeRule();Accessible.name:"Rule label"}
                            Label {text:"Match";Layout.alignment:Qt.AlignVCenter}
                            RowLayout {
                                Layout.fillWidth:true
                                UsableComboBox {id:ruleScope;objectName:"ruleScope";Accessible.name:"Rule scope";model:["Transaction","Split"];onActivated:if(!ruleSync){writeRule()}}
                                UsableComboBox {id:ruleInput;objectName:"ruleInput";Accessible.name:"Rule source field";model:ruleScope.currentIndex===1?["Parent payee","Memo","Category"]:["Payee","Memo","Category"];onActivated:if(!ruleSync)writeRule()}
                            }
                            Label {objectName:"rulePatternLabel";text:"Pattern";Layout.alignment:Qt.AlignVCenter}
                            NavigableTextField {id:ruleExpression;objectName:"ruleExpression";placeholderText:"Expression";Layout.fillWidth:true;onTextEdited:{ruleAssistNote.text="";syncAssist();writeRule()} Accessible.name:"Rule expression"}
                            Item {implicitWidth:0;implicitHeight:0;Layout.preferredWidth:0;Layout.preferredHeight:0;Layout.fillWidth:false;Layout.alignment:Qt.AlignLeft}
                            Label {
                                objectName:"rulePatternKey";Layout.fillWidth:true;textFormat:Text.PlainText
                                font.pixelSize:12;fontSizeMode:Text.HorizontalFit;minimumPixelSize:10
                                property string firstLine:"^ start · $ end · . any character · .* any text"
                                property string secondLine:"* zero or more · + one or more (of the preceding item) · \\Q…\\E literal text"
                                text:firstLine+(width>=850?" · ":"\n")+secondLine
                                Accessible.name:text
                            }
                            Item {implicitWidth:0;implicitHeight:0;Layout.preferredWidth:0;Layout.preferredHeight:0;Layout.fillWidth:false;Layout.alignment:Qt.AlignLeft}
                            RowLayout {
                                CheckBox {id:ruleCaseSensitive;objectName:"ruleCaseSensitive";text:"Case sensitive";onClicked:if(!ruleSync)setCase(checked)}
                                CheckBox {id:ruleWholeField;objectName:"ruleWholeField";text:"Whole field";onClicked:if(!ruleSync)setWhole(checked)}
                            }
                            Item {visible:ruleAssistNote.text.length>0;implicitWidth:0;implicitHeight:0;Layout.preferredWidth:0;Layout.preferredHeight:0;Layout.fillWidth:false}
                            Label {id:ruleAssistNote;objectName:"ruleAssistNote";text:"";visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true;textFormat:Text.PlainText}
                            Label {text:"Changes";font.bold:true;Layout.columnSpan:2;Layout.topMargin:8}
                            Label {visible:ruleScope.currentIndex===0;text:"Payee (optional)";Layout.alignment:Qt.AlignVCenter}
                            NavigableTextField {id:rulePayeeTemplate;objectName:"rulePayeeTemplate";visible:ruleScope.currentIndex===0;placeholderText:"Payee template. ${0} through ${n}, and $$";Layout.fillWidth:true;onTextEdited:writeRule();Accessible.name:"Payee template"}
                            Label {text:"Memo (optional)";Layout.alignment:Qt.AlignVCenter}
                            NavigableTextField {id:ruleMemoTemplate;objectName:"ruleMemoTemplate";placeholderText:"Memo template. ${0} through ${n}, and $$";Layout.fillWidth:true;onTextEdited:writeRule();Accessible.name:"Memo template"}
                            Label {text:"Category";Layout.alignment:Qt.AlignVCenter}
                            CategoryCompletion {
                                id:ruleCategoryField;objectName:"ruleCategory"
                                Layout.fillWidth:true;Layout.minimumWidth:120;popupPreferredWidth:categorySelectorWidth
                                placeholderText:"Choose a category";restoreOnFocusLoss:false
                                model:sortedCategories((s.categories||[]).filter(c=>c.id===ruleCategoryId || (c.assignable && !c.archived && !c.deleted)))
                                savedText:{let row=model.find(c=>c.id===ruleCategoryId);return row?row.path:""}
                                onChoiceAccepted:function(choice, viaTab) {
                                    const changed=choice.id!==ruleCategoryId
                                    ruleCategoryId=choice.id
                                    writeRule()
                                    if(viaTab && changed && ruleReturnsAfterApply && ruleApplyButton.enabled && ruleApplyButton.visible) {
                                        ruleApplyButton.forceActiveFocus(Qt.TabFocusReason)
                                        revealRuleEditor()
                                    } else ruleTransactionScope.forceActiveFocus()
                                }
                                onForwardRequested:ruleTransactionScope.forceActiveFocus()
                                onBackwardRequested:ruleMemoTemplate.forceActiveFocus()
                                onEscapeRequested:resetText()
                                Accessible.name:"Rule category"
                            }
                        }
                        RowLayout {
                            Button {objectName:"saveRules";text:rulePendingRemoval?"Save removal":"Save rule";visible:{let generation=ruleEditGeneration;return ruleChanged(ruleIndex)} enabled:visible;onClicked:saveRules()}
                            Button {objectName:"discardRules";text:rulePendingRemoval?"Keep rule":ruleIndex>=0 && ruleIndex<ruleModel.count && !savedRule(ruleModel.get(ruleIndex).id)?"Discard draft":"Discard changes";visible:{let generation=ruleEditGeneration;return ruleChanged(ruleIndex)} enabled:visible;onClicked:discardRule()}
                            Button {objectName:ruleIndex>=0?"deleteRule_"+ruleIndex:"removeSelectedRule";text:"Delete rule…";visible:ruleIndex>=0 && ruleIndex<ruleModel.count && !rulePendingRemoval && !!savedRule(ruleModel.get(ruleIndex).id);onClicked:deleteRule(ruleIndex)}
                        }
                        }
                        Label {textFormat:Text.PlainText;objectName:"ruleSearchEmpty";visible:ruleModel.count>0 && !anyRuleMatchesSearch;text:'No rules match “'+ruleSearch.text+'”.';wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Label {visible:ruleIndex>=0 && !ruleMatchesSearch(ruleModel.get(ruleIndex));text:"Selected rule is outside the search results."}
                        Label {objectName:"ruleApplyHelp";visible:ruleModel.count>0 && ruleIndex<0;text:"Select a rule to edit."}
                        Rectangle {
                            objectName:"ruleApplyDivider";visible:ruleCanRun
                            Layout.fillWidth:true;Layout.preferredHeight:1
                            Layout.topMargin:12;Layout.bottomMargin:28;color:theme.border
                        }
                        ColumnLayout {
                            visible:ruleCanRun;Layout.fillWidth:true
                            Label {textFormat:Text.PlainText;text:'Preview or Apply Rule “'+(ruleLabel.text||"Unnamed rule")+'”';font.bold:true;wrapMode:Text.Wrap;Layout.fillWidth:true}
                            GridLayout {
                                Layout.fillWidth:true;columns:rulesPage.availableWidth>=760?4:2
                                Label {text:"Account"}
                                UsableComboBox {objectName:"rulesAccount";Layout.fillWidth:true;Layout.minimumWidth:160;model:rulesAccountChoices;textRole:"name";Accessible.name:"Account";currentIndex:ruleApplyAllAccounts?0:Math.max(0,rulesAccountChoices.findIndex(a=>a.id===s.accountId));onActivated:function(index){rulePreviewKey="";if(index<=0){ruleApplyAllAccounts=true;return}ruleApplyAllAccounts=false;selectRulesAccount(index-1)}}
                                Label {visible:!!s.accountId;text:"Transactions"}
                                UsableComboBox {visible:!!s.accountId;id:ruleTransactionScope;objectName:"ruleTransactionScope";model:["All transactions","New transactions only"];currentIndex:0;Layout.preferredWidth:220}
                            }
                            Label {visible:!!s.accountId;text:"Uncategorized transactions only."}
                            RowLayout {
                                visible:!!s.accountId
                                Button {objectName:"previewThisRule";text:"Preview";enabled:ruleCanRun;onClicked:previewThisRule()}
                                Button {
                                    id:ruleApplyButton;objectName:"applyRules"
                                    text:{let generation=ruleEditGeneration;return !ruleChanged(ruleIndex)?"Apply rule":(ruleReturnsAfterApply?"Save, apply and back":"Save and apply rule")}
                                    enabled:applyReady()
                                    onClicked:applyRules()
                                    Keys.onPressed:function(event) {
                                        if(!ruleReturnsAfterApply || (event.key!==Qt.Key_Return && event.key!==Qt.Key_Enter))return
                                        event.accepted=true
                                        if(!event.isAutoRepeat)applyRules()
                                    }
                                }
                            }
                        }
                        Label {objectName:"rulePreviewStatus";visible:currentRulePreview;text:'Preview · '+(ruleLabel.text||"Unnamed rule")+' · '+rulesApplyScopeName+' · '+(ruleTransactionScope.currentIndex===1?"New transactions only":"All transactions");font.bold:true;wrapMode:Text.Wrap;Layout.fillWidth:true;textFormat:Text.PlainText}
                        Label {objectName:"rulePreviewBody";visible:currentRulePreview;text:(s.rulePreview||{}).summaryText||"";wrapMode:Text.Wrap;Layout.fillWidth:true;textFormat:Text.PlainText}
                        RowLayout {
                            visible:currentRulePreview && ((s.rulePreview||{}).records||[]).length>0;Layout.fillWidth:true;Layout.rightMargin:18+(ruleMatches.contentHeight>ruleMatches.height?rulesPage.effectiveScrollBarWidth:0)
                            Label {text:"Date";font.bold:true;Layout.preferredWidth:110}
                            Label {text:"Account";font.bold:true;Layout.preferredWidth:140}
                            Label {text:"Imported payee";font.bold:true;Layout.fillWidth:true}
                            Label {text:"Amount";font.bold:true;Layout.preferredWidth:160;horizontalAlignment:Text.AlignRight}
                        }
                        ListView {
                            id:ruleMatches;objectName:"ruleMatches";model:currentRulePreview?((s.rulePreview||{}).records||[]):[]
                            visible:count>0;Layout.fillWidth:true;Layout.preferredHeight:Math.min(360,Math.max(40,count*36))
                            Layout.rightMargin:contentHeight>height?rulesPage.effectiveScrollBarWidth:0
                            clip:true;reuseItems:true;boundsBehavior:Flickable.StopAtBounds
                            // The page scrollbar covers the right edge and would take this press.
                            ScrollBar.vertical:UsableScrollBar {objectName:"ruleMatchesScrollBar"}
                            delegate:RowLayout {
                                required property var modelData
                                required property int index
                                width:ruleMatches.width-18;height:36;spacing:8
                                Label {text:modelData.date;textFormat:Text.PlainText;Layout.preferredWidth:110;elide:Text.ElideRight}
                                Label {objectName:"ruleMatchAccount_"+index;text:modelData.account||"";textFormat:Text.PlainText;Layout.preferredWidth:140;Layout.minimumWidth:0;elide:Text.ElideRight}
                                Label {objectName:"ruleMatchPayee_"+index;text:String(modelData.payee||"").replace(/[\r\n\t]+/g," ");textFormat:Text.PlainText;Layout.fillWidth:true;Layout.minimumWidth:0;elide:Text.ElideRight}
                                Label {text:modelData.amount;textFormat:Text.PlainText;Layout.preferredWidth:160;horizontalAlignment:Text.AlignRight;elide:Text.ElideRight}
                            }
                        }
                    }
                    }
                }
                UsableScrollView {
                    id:historyPage;objectName:"committedHistoryPage";anchors.fill:parent;visible:currentPage==="history";contentWidth:availableWidth;enabled:!workflow.busy
                    Column {
                        id:historyColumn;width:historyPage.availableWidth;spacing:10
                        Label {objectName:"historyHeading";text:"Change history";font.pixelSize:20}
                        Label {objectName:"historyIntro";visible:(s.history||[]).length>0;text:"Applied changes across this file, newest first. Undo reverses the first action.";wrapMode:Text.Wrap;width:parent.width}
                        Label {objectName:"historyEmpty";visible:(s.history||[]).length===0;text:"No applied changes to undo.";textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width}
                        Label {text:"Redo — next action first";visible:(s.redoHistory||[]).length>0;font.bold:true}
                        Repeater {
                            model:s.redoHistory||[]
                            delegate:Label {required property var modelData;required property int index;objectName:"historyRedo_"+index;text:modelData.label+(modelData.count?" · "+modelData.count+(modelData.count===1?" transaction":" transactions"):"");width:historyColumn.width;wrapMode:Text.Wrap}
                        }
                        Button {objectName:"historyRedo";text:"Redo";visible:(s.redoHistory||[]).length>0;enabled:!!s.canRedoAction && !workflow.busy;onClicked:redoEdit()}
                        Label {objectName:"historyNotice";visible:(s.historyNotice||"").length>0;text:s.historyNotice||"";textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width}
                        Repeater {
                            model:s.history||[]
                            delegate:Column {
                                id:historyAction
                                required property var modelData
                                required property int index
                                property string actionId: modelData.id||""
                                property bool open: historyOpenId===actionId
                                width:historyColumn.width;spacing:6
                                Button {objectName:"historyRow_"+index;width:parent.width;text:modelData.summary||"";highlighted:open;onClicked:{if(open){historyOpenId="";historySelectedKey="";return}historyOpenId=actionId;chooseHistoryMember(modelData)}}
                                Label {
                                    objectName:(modelData.undoWait||"").length?"historyUndoWait_"+index:""
                                    visible:(modelData.undoWait||"").length>0
                                    text:modelData.undoWait||""
                                    textFormat:Text.PlainText
                                    wrapMode:Text.Wrap
                                    width:parent.width
                                }
                                Column {
                                    visible:open;objectName:open?"historyOpen":"";width:parent.width;spacing:4
                                    Label {objectName:open && historyAccountsText(modelData)?"historyAccounts":"";visible:historyAccountsText(modelData).length>0;text:"Accounts: "+historyAccountsText(modelData);textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width}
                                    Label {objectName:open && (modelData.balance||"").length?"historyBalance":"";visible:(modelData.balance||"").length>0;text:modelData.balance||"";textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width}
                                    Repeater {
                                        model:modelData.changes||[]
                                        delegate:Label {
                                            required property var modelData
                                            required property int index
                                            objectName:historyAction.open?"historyChange_"+index:""
                                            text:modelData.text||"";textFormat:Text.PlainText;wrapMode:Text.Wrap;width:historyAction.width
                                        }
                                    }
                                    Repeater {
                                        model:modelData.members||[]
                                        delegate:Rectangle {
                                            id:historyMember
                                            required property var modelData
                                            required property int index
                                            property bool chosen: historySelectedKey===historyAction.actionId+":"+index
                                            width:historyAction.width;height:memberText.height;color:chosen?theme.selection:"transparent"
                                            Column {
                                                id:memberText;width:parent.width;spacing:2
                                                Label {objectName:historyAction.open?"historyMember_"+index:"";text:historyMember.modelData.line||"";color:theme.text;textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width}
                                                Repeater {
                                                    model:historyMember.modelData.changes||[]
                                                    delegate:Label {
                                                        required property var modelData
                                                        text:modelData.text||"";color:theme.text;textFormat:Text.PlainText;wrapMode:Text.Wrap;width:memberText.width;leftPadding:16
                                                    }
                                                }
                                                Label {visible:(historyMember.modelData.memoLine||"").length>0;text:historyMember.modelData.memoLine||"";color:theme.text;textFormat:Text.PlainText;wrapMode:Text.Wrap;width:parent.width;leftPadding:16}
                                                Repeater {
                                                    model:historyMember.modelData.splits||[]
                                                    delegate:Label {
                                                        required property var modelData
                                                        text:modelData||"";color:theme.text;textFormat:Text.PlainText;wrapMode:Text.Wrap;width:memberText.width;leftPadding:16
                                                    }
                                                }
                                            }
                                            MouseArea {anchors.fill:parent;enabled:!!historyMember.modelData.inLedger && !workflow.busy;onClicked:historySelectedKey=historyAction.actionId+":"+index}
                                        }
                                    }
                                    Label {
                                        objectName:open && (modelData.undoWait||"").length?"historyUndoWait":""
                                        visible:(modelData.undoWait||"").length>0
                                        text:modelData.undoWait||""
                                        textFormat:Text.PlainText
                                        wrapMode:Text.Wrap
                                        width:parent.width
                                    }
                                    Row {
                                        spacing:8
                                        Button {
                                            objectName:open && selectedHistoryMember(modelData)?"historyShowLedger":""
                                            visible:!!selectedHistoryMember(modelData)
                                            text:"Show in ledger"
                                            onClicked:{const row=selectedHistoryMember(modelData);if(!row)return;const batch=row.batch;const ordinal=row.ordinal;navigate("ledger");workflow.command("inspect",{batch:batch,ordinal:ordinal})}
                                        }
                                        Button {
                                            objectName:open && modelData.undoable!==false?"historyUndo":""
                                            visible:open && modelData.undoable!==false
                                            text:"Undo";onClicked:undoEdit()
                                        }
                                    }
                                }
                            }
                        }
                        Button {objectName:"moreCommittedHistory";text:"Older changes";visible:!!s.historyMore;onClicked:workflow.command("history",{before:s.historyCursor,append:true})}
                    }
                }
                UsableScrollView {
                    id:activeSettings;objectName:"activeSettings";anchors.fill:parent;visible:currentPage==="settings";enabled:!workflow.busy;contentWidth:availableWidth
                    ColumnLayout {
                        width:activeSettings.availableWidth;spacing:12
                        Label {text:"Settings";font.pixelSize:20}
                        Label {text:"Window";font.bold:true}
                        CheckBox {objectName:"rememberWindowPosition";text:"Remember window size and position";checked:workflow.rememberWindowPosition;onToggled:workflow.rememberWindowPosition=checked}
                        Label {text:"Updates";font.bold:true;visible:workflow.updates.available}
                        CheckBox {objectName:"checkForUpdates";text:"Check for updates";visible:workflow.updates.available;checked:workflow.updates.checkEnabled
                            onToggled:if(checked!==workflow.updates.checkEnabled)workflow.updates.checkEnabled=checked}
                        Label {visible:workflow.updates.available;Layout.fillWidth:true;wrapMode:Text.Wrap;text:"iSpentIt asks GitHub whether a newer version is available. Your file is not sent."}
                        Button {objectName:"checkForUpdatesNow";text:"Check for updates now";visible:workflow.updates.available;enabled:!workflow.updates.busy;onClicked:workflow.updates.checkNow()}
                        Item {Layout.fillWidth:true;Layout.preferredHeight:16}
                        Label {text:"Current file settings";font.bold:true}
                        Label {textFormat:Text.PlainText;text:s.path||"";Layout.fillWidth:true;wrapMode:Text.WrapAnywhere}
                        Item {Layout.fillWidth:true;Layout.preferredHeight:4}
                        DateFormatSelector {
                            id:fileDate;comboName:"fileDateFormat";customName:"fileCustomDateFormat";Layout.fillWidth:true
                            readonly property string savedFormat: s.dateFormat||"YYYY-MM-DD"
                            onSavedFormatChanged:setFormat(savedFormat)
                            onVisibleChanged:if(visible)setFormat(savedFormat)
                            Component.onCompleted:setFormat(savedFormat)
                        }
                        Button {
                            objectName:"saveDateFormat";text:"Save date format"
                            enabled:!!fileDate.example && fileDate.format!==fileDate.savedFormat
                            onClicked:{
                                const format=fileDate.format
                                guard(function(){workflow.command("date_format",{format:format})})
                            }
                        }
                        RowLayout {
                            CheckBox {objectName:"amountFormatting";text:"Use amount formatting";checked:s.amountFormatting===undefined?true:s.amountFormatting
                                onToggled:guard(function(){workflow.command("amount_format",{enabled:checked,style:s.amountStyle||"comma-dot"})})}
                            UsableComboBox {objectName:"amountFormatStyle";enabled:!!s.amountFormatting
                                model:["1,234.56","1.234,56","1 234,56"]
                                currentIndex:["comma-dot","dot-comma","space-comma"].indexOf(s.amountStyle||"comma-dot")
                                onActivated:guard(function(){workflow.command("amount_format",{enabled:true,style:["comma-dot","dot-comma","space-comma"][currentIndex]})})}
                        }
                        Label {text:"Use this style when entering amounts and calculations. Thousands separators are optional.";Layout.fillWidth:true;wrapMode:Text.Wrap}
                        CheckBox {objectName:"autoMergeReview";text:"Automatically merge one-to-one duplicate suggestions";checked:!!s.autoMerge
                            onToggled:if(checked!==!!s.autoMerge)guard(function(){workflow.command("automatic_review_settings",{kind:"merge",enabled:checked})})}
                        CheckBox {objectName:"autoLinkReview";text:"Automatically link one-to-one transfer suggestions";checked:!!s.autoLink
                            onToggled:if(checked!==!!s.autoLink)guard(function(){workflow.command("automatic_review_settings",{kind:"link",enabled:checked})})}
                        Label {text:"Applies after import in this file on this computer. Matches stay marked until you choose Accept transactions. Uncertain matches stay in Review.";Layout.fillWidth:true;wrapMode:Text.Wrap}
                        Button {objectName:"hiddenTransferSuggestions";text:"Hidden transfer matches…";onClicked:transferSuggestionSettings.open()}

                        ColumnLayout {
                            id:bankMatchSettings
                            Layout.fillWidth:true;visible:!!s.bankMatchSettingsAvailable
                            readonly property var availableAccounts: (s.accounts||[]).filter(account=>!account.bankMatchOptional)
                            readonly property var listedAccounts: (s.accounts||[]).concat(s.archivedAccounts||[]).filter(account=>account.bankMatchOptional)
                            Label {text:"Accounts that don’t need bank matches";font.bold:true}
                            Label {
                                text:"Choose accounts where you don’t import bank transactions. Accept transactions includes transfers iSpentIt created in these accounts when there’s no bank match to review. Possible matches still appear in Review."
                                Layout.fillWidth:true;wrapMode:Text.Wrap
                            }
                            Repeater {
                                model:bankMatchSettings.listedAccounts
                                delegate:RowLayout {
                                    required property var modelData
                                    Layout.fillWidth:true
                                    Label {text:modelData.name+(modelData.archived?" (archived)":"");textFormat:Text.PlainText;elide:Text.ElideRight;Layout.fillWidth:true}
                                    Button {
                                        objectName:"removeBankMatchOptional_"+modelData.id;text:"Remove";Accessible.name:"Remove "+modelData.name+" from accounts that don’t need bank matches"
                                        onClicked:workflow.command("bank_match_account_settings",{account:modelData.id,optional:false})
                                    }
                                }
                            }
                            RowLayout {
                                Layout.fillWidth:true
                                visible:bankMatchAccount.count>0
                                UsableComboBox {
                                    id:bankMatchAccount;objectName:"bankMatchAccount"
                                    model:bankMatchSettings.availableAccounts;textRole:"name";valueRole:"id"
                                    Layout.fillWidth:true;Accessible.name:"Account to add"
                                }
                                Button {
                                    objectName:"addBankMatchOptional";text:"Add account";enabled:bankMatchAccount.currentIndex>=0
                                    onClicked:workflow.command("bank_match_account_settings",{account:bankMatchAccount.currentValue,optional:true})
                                }
                            }
                        }
                        Item {Layout.fillWidth:true;Layout.preferredHeight:16}
                        Label {text:"Password";font.bold:true;visible:!!s.active}
                        Label {objectName:"passwordBackupReminder";visible:!!s.active;text:"Making a backup before changing the password is a good idea.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Label {objectName:"passwordMissingNote";visible:!!s.active && !s.passwordProtected;text:"This file has no password.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                        Label {visible:!!s.active && !!s.passwordProtected;text:"Current password"}
                        NavigableTextField {id:currentPassword;objectName:"currentPassword";visible:!!s.active;enabled:!!s.passwordProtected;echoMode:TextInput.Password;Layout.fillWidth:true;Accessible.name:"Current password"}
                        Label {visible:!!s.active;text:"New password"}
                        NavigableTextField {id:newPassword;objectName:"newPassword";visible:!!s.active;echoMode:TextInput.Password;Layout.fillWidth:true;Accessible.name:"New password"}
                        Label {visible:!!s.active;text:"Confirm new password"}
                        NavigableTextField {id:confirmPassword;objectName:"confirmPassword";visible:!!s.active;echoMode:TextInput.Password;Layout.fillWidth:true;Accessible.name:"Confirm new password";onAccepted:if(changePasswordButton.enabled)changePasswordButton.clicked()}
                        Button {
                            id:changePasswordButton;objectName:"changePassword";visible:!!s.active;text:"Change password"
                            enabled:{
                                if(!s.active)return false
                                const protectedFile=!!s.passwordProtected
                                if(protectedFile && !workflow.passwordMatches(currentPassword.text))return false
                                if(newPassword.text!==confirmPassword.text)return false
                                if(!protectedFile && newPassword.text.length===0)return false
                                return true
                            }
                            onClicked:{
                                if(newPassword.text.length===0 && confirmPassword.text.length===0)removePasswordDialog.open()
                                else workflow.command("change_password",{current:currentPassword.text,password:newPassword.text,confirmation:confirmPassword.text,remove:false})
                            }
                        }
                    }
                }
                ColumnLayout {
                    id:ledgerPage;objectName:"ledgerPage"
                    parent:window.reportLedger?reportsWorkspace.ledgerHost:workspaceBody;anchors.fill:parent;visible:currentPage==="ledger" || window.reportLedger
                    enabled:!workflow.busy || workflow.selecting
                    readonly property bool searchShortcutsEnabled: !!s.active && search.visible && search.enabled &&
                        !workflow.busy && !ledgerContext.visible && !ledgerCategoryMenu.visible
                    Shortcut {
                        sequence:"Alt+F";autoRepeat:false
                        enabled:ledgerPage.searchShortcutsEnabled
                        onActivated:{
                            if (!search.activeFocus) search.forceActiveFocus()
                            else if (ledger.count>0) ledger.forceActiveFocus()
                        }
                    }
                    Shortcut {
                        sequence:"Alt+Shift+F";autoRepeat:false
                        enabled:ledgerPage.searchShortcutsEnabled && (search.text.length>0 || search.hasAppliedFilter)
                        onActivated:clearLedgerSearch(false)
                    }
            RowLayout {
                Layout.fillWidth:true
                ClearableSearchField {id:search;objectName:"ledgerSearch";clearObjectName:"clearFilter";hasAppliedFilter:!!s.filter;onClearRequested:clearLedgerSearch(true);placeholderText:'Search · category:Auto · period:may..june · source: · regex:"pattern"';maximumLength:4096;Layout.fillWidth:true;onAccepted:guard(query);Keys.onEscapePressed:clearLedgerSearch(false);Accessible.name:"Ledger search"}
                Button {objectName:"searchHelp";text:"Search help";focusPolicy:Qt.TabFocus;onClicked:openContextHelp("help:search-examples")}
                Button {objectName:"applyFilter";text:"Apply";onClicked:guard(query)}
                Button {objectName:"addTransaction";visible:!window.reportLedger;text:"+ New transaction";enabled:!s.readOnly && !workflow.busy;onClicked:addTransaction();ToolTip.visible:hovered;ToolTip.text:"Add transaction";Accessible.name:"Add transaction"}
            }
            ColumnLayout {
                objectName:"ledgerDuplicateBar";Layout.fillWidth:true;visible:!window.reportLedger && (!!duplicateOrigin || !!transferOrigin || s.reviewReady===false || Object.values(duplicateRows).some(row=>row.account===s.accountId) || transferDoublesInAccount)
                RowLayout {
                    Layout.fillWidth:true
                    Label {objectName:"ledgerDuplicateSummary";Layout.fillWidth:true;textFormat:Text.PlainText;wrapMode:Text.Wrap
                        text:transferOrigin?("Same payment · "+((transferPeer||(transferOrigin.peers||[])[0]||{}).bankPayee||"")+" ↔ "+((transferPeer||(transferOrigin.peers||[])[0]||{}).createdPayee||"extra entry")+(transferPeer?"":" · Select the other marked row")):duplicateOrigin?"Possible duplicate · "+duplicateCandidates.length+" possible "+(duplicateCandidates.length===1?"match":"matches")+" · Selected — "+duplicateOrigin.payee+" · "+duplicatePostingStatus(duplicateOrigin)+(duplicateCandidate?" · Match — "+duplicateCandidate.payee+" · "+duplicatePostingStatus(duplicateCandidate):" · Choose a possible match"):(s.reviewReady===false?"Checking for possible duplicates…":(transferDoublesInAccount&&Object.values(duplicateRows).some(row=>row.account===s.accountId)?"Review possible duplicates and payments shown twice in this account.":transferDoublesInAccount?"Review payments shown twice in this account.":"Review possible duplicates in this account."))}
                    Button {objectName:"ledgerDuplicateNext";text:"Next possible duplicate";visible:Object.values(duplicateRows).some(row=>row.account===s.accountId);onClicked:nextLedgerDuplicate()}
                    Button {objectName:"ledgerSamePaymentNext";text:"Next same payment";visible:transferDoublesInAccount;onClicked:nextTransferDouble()}
                }
                RowLayout {
                    visible:!!duplicateOrigin && !transferOrigin;Layout.fillWidth:true
                    UsableComboBox {
                        objectName:"ledgerDuplicateCandidates";visible:duplicateCandidates.length>1
                        Layout.preferredWidth:280;popupPreferredWidth:510
                        model:duplicateCandidates.map(row=>({key:row.key,label:duplicatePostingStatus(row)+" · "+row.date+" · "+row.payee}))
                        textRole:"label";currentIndex:duplicateCandidates.findIndex(row=>duplicateCandidate && row.key===duplicateCandidate.key)
                        displayText:duplicateCandidate?duplicatePostingStatus(duplicateCandidate):"Choose a possible match"
                        Accessible.name:"Possible duplicate matches"
                        onActivated:function(choice){duplicateCandidateKey=model[choice].key}
                    }
                    Button {objectName:"ledgerDuplicateMerge";text:"Merge";enabled:!!duplicateCandidate && !s.readOnly;onClicked:resolveLedgerDuplicate("merge",false)}
                    Button {objectName:"ledgerDuplicateSeparate";text:"Keep this pair separate";enabled:!!duplicateCandidate && !s.readOnly;onClicked:resolveLedgerDuplicate("separate",false)}
                    Button {objectName:"ledgerDuplicateNone";text:"None of these match";visible:duplicateCandidates.length>1;enabled:!s.readOnly;onClicked:resolveLedgerDuplicate("separate",true)}
                    Button {objectName:"ledgerDuplicateShow";text:duplicateCandidate && workflow.occurrenceIndex(duplicateCandidate.batch,duplicateCandidate.ordinal)<0?"Reveal hidden match (clear filter)":"Show match";enabled:!!duplicateCandidate;onClicked:showDuplicateInLedger(duplicateCandidate,duplicateOrigin)}
                    Label {
                        objectName:"ledgerDuplicateSurvivor";Layout.fillWidth:true;textFormat:Text.PlainText;wrapMode:Text.Wrap
                        text:duplicateSurvivor?"Keeps the "+(duplicateSurvivor.key===duplicateOrigin.key?"Selected":"Match")+" row"+(duplicateSurvivor.transferLinked?" and its account link.":"."):(duplicateCandidate?"Choose which row to keep when merging.":"")
                    }
                }
                RowLayout {
                    visible:!!transferOrigin;Layout.fillWidth:true
                    UsableComboBox {objectName:"ledgerSamePaymentCandidates";visible:!!transferOrigin && (transferOrigin.peers||[]).length>1;Layout.preferredWidth:280;model:transferOrigin?(transferOrigin.peers||[]):[];textRole:"payee";currentIndex:transferOrigin?(transferOrigin.peers||[]).findIndex(peer=>transferPeer && peer.key===transferPeer.key):-1;displayText:currentIndex<0?"Choose the other row":currentText;onActivated:transferPeerKey=model[currentIndex].key}
                    Button {objectName:"ledgerSamePaymentMerge";text:"Merge";enabled:!!transferPeer && !transferPeer.needsSplit && !s.readOnly;onClicked:ledgerMerge()}
                    Button {objectName:"ledgerSamePaymentNo";text:"Not this transfer";enabled:!!transferPeer && !s.readOnly;onClicked:guard(function(){captureLedgerView("review");answerReview({key:transferPeer.question},"not_linked",[])})}
                    Button {objectName:"ledgerSamePaymentShow";text:transferPeer && workflow.occurrenceIndex(transferPeer.batch,transferPeer.ordinal)<0?"Reveal hidden match (clear filter)":"Show match";enabled:!!transferPeer;onClicked:showTransferPeer()}
                    Label {Layout.fillWidth:true;textFormat:Text.PlainText;wrapMode:Text.Wrap;text:transferPeer && transferPeer.needsSplit?"This payment has more than one split. Open Review and choose Split to link.":(transferPeer?"Keeps the bank transaction in this account and removes the extra entry. "+transferPeer.otherAccount+" keeps its payment.":"")}
                }
            }
            UsableScrollView {
                id:ledgerScroll;objectName:"ledgerScroll";Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                // Before a drag, a narrow window keeps a 1080-wide sheet. After a drag, the sheet is the columns.
                contentWidth:window.ledgerSheetWidth;contentHeight:availableHeight
                Item {
                    id:ledgerSheet;width:ledgerScroll.contentWidth;height:ledgerScroll.availableHeight
            Row {
                id:ledgerHeader;spacing:0
                Repeater {
                    id:ledgerHeaders
                    model:window.reportLedger?["Date","Payee","Account","Category","Withdrawal","Deposit","In report"]:["Date","Payee","Category","Withdrawal","Deposit","Balance"]
                    Item {
                        id:headerCell
                        required property string modelData;required property int index
                        property alias headerButton:columnHeader
                        width:window.ledgerColumnWidth(index);height:columnHeader.implicitHeight
                        Button {
                            id:columnHeader
                            anchors.fill:parent
                            objectName:"ledgerColumn_"+index
                            readonly property int sortColumn:window.reportLedger?(index===6?-1:index===2?6:index>2?index-1:index):index
                            text:modelData+(sortColumn===(s.sort||0)?(s.descending?" ▼":" ▲"):"")
                            enabled:sortColumn>=0;onClicked:guard(function(){query(sortColumn,s.sort===sortColumn?!s.descending:false)})
                        }
                        MouseArea {
                            id:columnResize
                            objectName:"ledgerColumnResize_"+index
                            anchors.right:parent.right;anchors.top:parent.top;anchors.bottom:parent.bottom;width:8;z:2
                            hoverEnabled:true;cursorShape:Qt.SplitHCursor;preventStealing:true;acceptedButtons:Qt.LeftButton
                            property real pressSceneX:0
                            property real pressWidth:0
                            property bool moved:false
                            onPressed:function(mouse) {
                                pressSceneX=mapToItem(null, mouse.x, mouse.y).x
                                pressWidth=window.ledgerColumnWidth(index)
                                moved=false
                                mouse.accepted=true
                            }
                            onPositionChanged:function(mouse) {
                                if(!pressed) return
                                if(!moved) {
                                    window.beginLedgerColumnResize()
                                    pressWidth=window.ledgerColumnWidth(index)
                                    moved=true
                                }
                                window.setLedgerColumnWidth(index, pressWidth+mapToItem(null, mouse.x, mouse.y).x-pressSceneX)
                            }
                            onReleased:if(moved) window.finishLedgerColumnResize()
                            onCanceled:if(moved) window.finishLedgerColumnResize()
                            onDoubleClicked:function(mouse) {moved=false;window.fitLedgerColumn(index);mouse.accepted=true}
                            // A short groove so the edge is visible before the pointer arrives.
                            // Shadow on the left and a light lip on the right read as a dent.
                            Item {
                                objectName:"ledgerColumnDimple_"+index
                                width:3;height:Math.round(Math.min(16, parent.height*0.5))
                                anchors.horizontalCenter:parent.horizontalCenter;anchors.verticalCenter:parent.verticalCenter
                                visible:!columnResize.containsMouse && !columnResize.pressed
                                readonly property color face: theme.button
                                Rectangle {width:1;height:parent.height;color:Qt.darker(parent.face, theme.dark?1.45:1.18)}
                                Rectangle {x:1;width:1;height:parent.height;color:Qt.darker(parent.face, theme.dark?1.2:1.06)}
                                Rectangle {x:2;width:1;height:parent.height;color:Qt.lighter(parent.face, theme.dark?1.45:1.22)}
                            }
                            Rectangle {
                                objectName:"ledgerColumnEdge_"+index
                                anchors.horizontalCenter:parent.horizontalCenter;anchors.top:parent.top;anchors.bottom:parent.bottom
                                width:3;color:theme.focus;visible:columnResize.containsMouse || columnResize.pressed
                            }
                        }
                    }
                }
            }
            ListView {
                id:ledger;objectName:"durableLedger";clip:true;model:workflow;reuseItems:true;highlightFollowsCurrentItem:false
                y:ledgerHeader.height;width:ledgerSheet.width
                height:Math.max(0, ledgerSheet.height-ledgerHeader.height-(ledgerScroll.contentWidth>ledgerScroll.availableWidth+1?16:0))
                // Cached offscreen delegates incubate asynchronously across model resets.
                // Visible delegates remain virtualized and reusable without that queue.
                cacheBuffer:0
                MouseArea {parent:ledger;anchors.fill:parent;z:-1;acceptedButtons:Qt.RightButton;enabled:!workflow.busy;onClicked:openLedgerContext(-1)}
                Accessible.role:Accessible.List
                Accessible.name:"Transactions in "+(s.name||"account")
                Accessible.description:"Use Up and Down to move one row. Page Up and Page Down move one screen. Shift extends the selection. Enter reviews a transaction."
                activeFocusOnTab:true
                Keys.onPressed: function(event) {
                    // Keep text fields and modal dialogs in charge of their own keys.
                    if(ledgerKeyboardFocused && !workflow.busy) {
                        if(event.matches(StandardKey.SelectAll)) {
                            workflow.command("select",{mode:"all"});event.accepted=true;return
                        }
                        // Qt maps ControlModifier to Command on macOS. Deselect has
                        // no native Qt binding there or on Windows, so supply one.
                        if(event.matches(StandardKey.Deselect) || (event.key===Qt.Key_A && event.modifiers===(Qt.ControlModifier|Qt.ShiftModifier))) {
                            workflow.command("select",{mode:"none"});event.accepted=true;return
                        }
                    }
                    if(event.key===Qt.Key_Up || event.key===Qt.Key_Down || event.key===Qt.Key_Home || event.key===Qt.Key_End) {
                        let current=s.selectionIndex===undefined?-1:s.selectionIndex
                        let next=event.key===Qt.Key_Home?0:event.key===Qt.Key_End?count-1:Math.max(0,Math.min(count-1,current+(event.key===Qt.Key_Down?1:-1)))
                        if(next>=0 && next<count){selectLedgerRow(next,event.modifiers);positionViewAtIndex(next,ListView.Contain)}
                        event.accepted=true
                    } else if((event.key===Qt.Key_PageUp || event.key===Qt.Key_PageDown) && pageLedger(event.key===Qt.Key_PageDown, event.modifiers)) {
                        event.accepted=true
                    } else if(event.key===Qt.Key_Return || event.key===Qt.Key_Enter) {
                        let id=workflow.rowIdentity(s.selectionIndex===undefined?-1:s.selectionIndex)
                        if(id.batch)inspectRecord(id.batch,id.ordinal)
                        event.accepted=true
                    } else if(event.key===Qt.Key_Delete && s.bulkSupported && (s.selectionCount||0)>0) {
                        removeSelected();event.accepted=true
                    }
                }
                ScrollBar.vertical:UsableScrollBar {
                    objectName:"ledgerScrollBar";parent:ledgerScroll
                    x:ledgerScroll.width-width;y:ledger.mapToItem(ledgerScroll, 0, 0).y;height:ledger.height
                }
                delegate:Rectangle {
                    readonly property bool ledgerSelectionRow:true
                    required property var record
                    required property int index
                    id: ledgerRow
                    objectName:"ledgerRow_"+index
                    Accessible.role:Accessible.ListItem
                    Accessible.name:record.date+", "+record.payee+", "+record.category+", withdrawal "+record.withdrawal+", deposit "+record.deposit+", balance "+record.balance+" "+(s.currency||"")+", "+record.status
                    Accessible.description:(duplicateRole?duplicateRole+" for duplicate comparison. ":possibleDuplicate?"Possible duplicate. ":"")+(samePayment?"Same payment. ":"")+(mergedMark?"Merged. ":"")+(linkedMark?linkedRows[duplicateKey]+". ":"")+(record.importWarning||"")
                    Accessible.selectable:true
                    Accessible.selected:!!(s.selectionKeys||{})[record.batch+":"+record.ordinal]
                    Accessible.focusable:true
                    Accessible.focused:ledger.activeFocus && index===s.selectionIndex
                    Accessible.onPressAction:{ledger.forceActiveFocus();selectLedgerRow(index,0)}
                    property bool expanded: !window.editorClosed && record.batch===selected.batch && record.ordinal===selected.ordinal
                    function syncEditorHost() {
                        if(expanded)window.ledgerEditorHost=ledgerRow
                        else if(window.ledgerEditorHost===ledgerRow)window.ledgerEditorHost=null
                    }
                    onExpandedChanged:syncEditorHost()
                    Component.onCompleted:syncEditorHost()
                    ListView.onReused:{syncEditorHost();columnTipKey=""}
                    property string columnTipKey:""
                    function setColumnTip(key, active) {
                        if(active) columnTipKey=key
                        else if(columnTipKey===key) columnTipKey=""
                    }
                    Component.onDestruction:if(window.ledgerEditorHost===ledgerRow)window.ledgerEditorHost=null
                    property bool viewingSplits: !!window.splitViews[window.splitKey(record)] && record.splits.length>1
                    property alias editorSlot: rowEditorSlot
                    readonly property int rowHeight:34
                    width:ledger.width-20;height:rowHeight+(expanded?editor.height:splitPreview.height);color:(s.selectionKeys||{})[record.batch+":"+record.ordinal]?theme.selection:record.status==="Draft"?(index%2===0?theme.draft:theme.draftAlternate):(index%2===0?theme.row:theme.rowAlternate)
                    readonly property string duplicateKey:record.batch+":"+record.ordinal
                    readonly property bool possibleDuplicate:!window.reportLedger && !!duplicateRows[duplicateKey]
                    readonly property bool samePayment:!window.reportLedger && !!transferDoubleRows[duplicateKey]
                    readonly property bool mergedMark:!window.reportLedger && !!mergedRows[duplicateKey]
                    readonly property bool linkedMark:!window.reportLedger && !!linkedRows[duplicateKey]
                    readonly property string duplicateRole:!possibleDuplicate || !duplicateCandidate || transferOrigin?"":duplicateKey===duplicateOriginKey?"Selected":duplicateKey===duplicateCandidate.key?"Match":""
                    readonly property bool comparingPayment:samePayment && !!transferOrigin && (duplicateKey===transferOrigin.key || (transferOrigin.peers||[]).some(peer=>peer.key===duplicateKey))
                    readonly property string attentionTip:(record.importWarning?record.importWarning+" ":"")+(possibleDuplicate?"Possible duplicate":"")+(samePayment?(possibleDuplicate?" · ":"")+"Same payment":"")+(mergedMark?((possibleDuplicate||samePayment)?" · ":"")+"Merged":"")+(linkedMark?((possibleDuplicate||samePayment||mergedMark)?" · ":"")+linkedRows[duplicateKey]:"")
                    border.width:comparingPayment?2:!duplicateRole && (s.selectionKeys||{})[duplicateKey]?1:0
                    border.color:comparingPayment?theme.transferDuplicate:theme.focus
                    Rectangle {
                        visible:!!ledgerRow.duplicateRole
                        width:parent.width;height:ledgerRow.rowHeight
                        color:"transparent";border.width:2;border.color:theme.duplicate
                    }
                    Row {
                        Rectangle {width:possibleDuplicate?4:0;height:ledgerRow.rowHeight;visible:ledgerRow.possibleDuplicate;color:theme.duplicate}
                        Rectangle {width:samePayment?4:0;height:ledgerRow.rowHeight;visible:ledgerRow.samePayment;color:theme.transferDuplicate}
                        Rectangle {width:mergedMark?4:0;height:ledgerRow.rowHeight;visible:ledgerRow.mergedMark;color:theme.merged}
                        Rectangle {width:linkedMark?4:0;height:ledgerRow.rowHeight;visible:ledgerRow.linkedMark;color:theme.linked}
                        Rectangle {width:4;height:ledgerRow.rowHeight;visible:!!record.importWarning;color:theme.warning}
                    }
                    ToolTip.visible:duplicateHover.hovered && attentionTip.length>0 && columnTipKey.length===0
                    ToolTip.text:attentionTip
                    HoverHandler {id:duplicateHover}
                    MouseArea {width:parent.width;height:ledgerRow.rowHeight;acceptedButtons:Qt.LeftButton|Qt.RightButton
                        onClicked:function(mouse){pressLedgerLine(ledgerRow.index,mouse.button,mouse.modifiers)}
                        onDoubleClicked:function(mouse){openLedgerLine(record,mouse)}
                    }
                    Row {
                        width:parent.width;height:ledgerRow.rowHeight;spacing:0
                        Repeater {model:window.reportLedger?[record.date,record.payee,record.reportAccount,record.category,record.withdrawal,record.deposit,record.reportMatches?record.reportIncluded:"No longer included"]:[record.date,record.payee,record.category,record.withdrawal,record.deposit,record.balance]
                            Item {
                                id:ledgerCell
                                required property int index
                                width:window.ledgerColumnWidth(index);height:ledgerRow.rowHeight
                                HoverHandler {
                                    id:cellHover
                                    onHoveredChanged:ledgerRow.setColumnTip("cell-"+index, hovered && ledgerCellText.visible && ledgerCellText.truncated && ledgerCellText.text.length>0)
                                }
                                TransferArrow {id:rowTransfer;anchors.verticalCenter:parent.verticalCenter;objectName:index===window.ledgerCategoryColumn?"ledgerTransferArrow_"+ledgerRow.index:"";destination:index===window.ledgerCategoryColumn?window.firstLedgerTransfer(record):null}
                                Label {
                                    id:duplicateRowRole
                                    visible:index===1 && !!ledgerRow.duplicateRole
                                    anchors.left:parent.left;anchors.verticalCenter:parent.verticalCenter
                                    width:Math.min(implicitWidth,parent.width)
                                    leftPadding:6;rightPadding:6;topPadding:2;bottomPadding:2
                                    text:visible?ledgerRow.duplicateRole:"";elide:Text.ElideRight
                                    font.bold:true;color:theme.duplicate
                                }
                                Label {
                                    id:ledgerCellText
                                    objectName:"ledgerCellText_"+ledgerRow.index+"_"+index
                                    anchors.fill:parent;anchors.leftMargin:index===window.ledgerCategoryColumn?32:index===0?8:duplicateRowRole.visible?duplicateRowRole.width:0;textFormat:Text.PlainText;text:window.ledgerColumnText(record, index);elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter;horizontalAlignment:index>window.ledgerCategoryColumn?Text.AlignRight:Text.AlignLeft;visible:index!==window.ledgerCategoryColumn || record.splits.length<2
                                }
                                PlainTip {
                                    objectName:"ledgerCellTip_"+ledgerRow.index+"_"+index
                                    visible:cellHover.hovered && ledgerCellText.visible && ledgerCellText.truncated && ledgerCellText.text.length>0
                                    text:window.wrappedTip(ledgerCellText.text)
                                }
                                LedgerAction {
                                    anchors.fill:parent;anchors.leftMargin:32;visible:index===window.ledgerCategoryColumn && record.splits.length>1
                                    textAlignment:Text.AlignLeft
                                    objectName:index===window.ledgerCategoryColumn && record.batch.length?"splitToggle_"+record.ordinal:""
                                    text:(ledgerRow.viewingSplits?"▾ ":"▸ ")+record.splits.length+" splits"
                                    enabled:!workflow.busy && !ledgerRow.expanded
                                    Accessible.name:(ledgerRow.viewingSplits?"Hide":"Show")+" saved splits for "+record.payee
                                    onClicked:window.toggleSplits(record)
                                }
                            }
                        }
                    }
                    Loader {
                        id:splitPreview;objectName:record.batch.length?"splitPreview_"+record.ordinal:""
                        x:12;y:ledgerRow.rowHeight;width:parent.width-24
                        active:ledgerRow.viewingSplits && !ledgerRow.expanded
                        height:item?Math.min(160,item.contentHeight):0
                        visible:active
                        sourceComponent:ListView {
                        clip:true;reuseItems:true;model:record.splits
                        ScrollBar.vertical:UsableScrollBar {}
                        header:Label {objectName:"ledgerSplitHeader_"+record.ordinal;text:"Saved splits (read-only) · "+(s.currency||"");height:26;width:splitPreview.width;verticalAlignment:Text.AlignVCenter;textFormat:Text.PlainText}
                        delegate:Item {
                            id:splitLine
                            required property var modelData
                            required property int index
                            objectName:"ledgerSplitLine_"+record.ordinal+"_"+index
                            property bool includedInReport:window.reportLedger && (record.reportAllocations||[]).indexOf(modelData.allocationId)>=0
                            width:splitPreview.width;height:30
                            Row {
                            anchors.fill:parent;spacing:8
                            Item {
                                width:parent.width*0.25;height:30
                                TransferArrow {id:splitTransfer;objectName:"splitTransferArrow_"+splitLine.modelData.allocationId;destination:window.ledgerTransfer(record,splitLine.modelData)}
                                Label {
                                    id:splitCategoryText
                                    objectName:"ledgerSplitCategory_"+ledgerRow.index+"_"+splitLine.index
                                    anchors.fill:parent;anchors.leftMargin:splitTransfer.visible?32:0;verticalAlignment:Text.AlignVCenter;textFormat:Text.PlainText;text:(splitLine.includedInReport?"● ":"")+(s.categoriesSupported?splitLine.modelData.categoryDisplay:(splitLine.modelData.category || "Uncategorized"));elide:Text.ElideRight
                                }
                                HoverHandler {id:splitCategoryHover;onHoveredChanged:ledgerRow.setColumnTip("split-category-"+splitLine.index, hovered && splitCategoryText.truncated && splitCategoryText.text.length>0)}
                                PlainTip {objectName:"ledgerSplitCategoryTip_"+ledgerRow.index+"_"+splitLine.index;visible:splitCategoryHover.hovered && splitCategoryText.truncated && splitCategoryText.text.length>0;text:window.wrappedTip(splitCategoryText.text)}
                            }
                            Item {
                                width:parent.width*0.5;height:30
                                Label {
                                    id:splitMemoText
                                    objectName:"ledgerSplitMemo_"+ledgerRow.index+"_"+splitLine.index
                                    anchors.fill:parent;verticalAlignment:Text.AlignVCenter
                                    textFormat:Text.PlainText;text:splitLine.modelData.memo;elide:Text.ElideRight
                                }
                                HoverHandler {id:splitMemoHover;onHoveredChanged:ledgerRow.setColumnTip("split-memo-"+splitLine.index, hovered && splitMemoText.truncated && splitMemoText.text.length>0)}
                                PlainTip {objectName:"ledgerSplitMemoTip_"+ledgerRow.index+"_"+splitLine.index;visible:splitMemoHover.hovered && splitMemoText.truncated && splitMemoText.text.length>0;text:window.wrappedTip(splitMemoText.text)}
                            }
                            Label {textFormat:Text.PlainText;text:splitLine.modelData.amount;width:parent.width*0.2;horizontalAlignment:Text.AlignRight;verticalAlignment:Text.AlignVCenter}
                            }
                        }
                    }
                    }
                    MouseArea {
                        id:splitClickArea
                        // The open split lines sit in a nested list that keeps the press. This area covers them.
                        y:ledgerRow.rowHeight;x:splitPreview.x;z:2
                        width:parent.width-x-(splitPreview.item && splitPreview.item.contentHeight>splitPreview.height+1?18:0)
                        height:Math.max(0,parent.height-y)
                        visible:ledgerRow.viewingSplits && !ledgerRow.expanded
                        function arrowAt(px,py) {
                            function scan(item) {
                                if(!item || !item.visible) return null
                                if(String(item.objectName||"").indexOf("splitTransferArrow_")===0) {
                                    const local=item.mapFromItem(splitClickArea,px,py)
                                    if(local.x>=0 && local.y>=0 && local.x<=item.width && local.y<=item.height) return item.destination
                                }
                                const kids=item.visibleChildren
                                for(let i=0;i<kids.length;++i) {const found=scan(kids[i]);if(found) return found}
                                return null
                            }
                            return scan(splitPreview)
                        }
                        acceptedButtons:Qt.LeftButton|Qt.RightButton
                        onClicked:function(mouse){const destination=arrowAt(mouse.x,mouse.y);if(destination && mouse.button===Qt.LeftButton){window.showCounterpart(destination);return}pressLedgerLine(ledgerRow.index,mouse.button,mouse.modifiers)}
                        onDoubleClicked:function(mouse){if(arrowAt(mouse.x,mouse.y))return;openLedgerLine(record,mouse)}
                    }
                    Item {id:rowEditorSlot;y:ledgerRow.rowHeight;width:parent.width;height:ledgerRow.expanded?editor.height:0}
                }
            }
                }
            }
            Label {visible:!window.reportLedger;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true;text: "Filtered totals · withdrawals (signed): "+(s.withdrawals||"unavailable")+" · deposits: "+(s.deposits||"unavailable")}
            Item {
                id:reviewPanel;objectName:"reviewPanel"
                Layout.fillWidth:true;Layout.preferredHeight:editor.visible && !editor.inlineRow?editor.height:0
            }
            }
            }
        }
    }
    }
    Frame {
        id:editor;objectName:"transactionEditor"
        // One persistent editor, visually attached to the inspected transaction.
        // Its fields and split buffer never belong to a recycled delegate.
        property bool inlineRow: !!window.ledgerEditorHost && window.ledgerEditorHost.expanded
        parent:inlineRow?window.ledgerEditorHost.editorSlot:reviewPanel
        visible:!!s.active && !!selected.batch && !window.editorClosed && (currentPage==="ledger" || window.reportLedger)
        Keys.priority:Keys.AfterItem
        Keys.onPressed:function(event) {
            if(event.key===Qt.Key_Return || event.key===Qt.Key_Enter)event.accepted=true
            else if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}

        }
        enabled:!workflow.busy
        width:parent.width;height:330
        UsableScrollView {
            id:editorScroll;objectName:"editorScroll"
            anchors.fill:parent;contentWidth:availableWidth
            leftPadding:8;rightPadding:24
            ColumnLayout {
                width:editorScroll.availableWidth
                Label {textFormat:Text.PlainText;text:"Imported amount: "+(selected.original||"Unavailable");visible:!!selected.original;wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {textFormat:Text.PlainText;text:selected.diagnostic||"";color:theme.error;visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {objectName:"transactionImportWarning";text:selected.importWarning||"";color:theme.warning;visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {textFormat:Text.PlainText;text:selected.sourceClasses ? "Details from file — "+selected.sourceClasses : "";visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {textFormat:Text.PlainText;text:selected.committed && !s.committedChangesSupported?"This file does not support editing accepted transactions.":"";visible:text.length>0;wrapMode:Text.Wrap;Layout.fillWidth:true}
                RowLayout {
                    visible:!!selected.draft
                    NavigableTextField {
                        id:editDate;objectName:"durableDate";KeyNavigation.tab:editPayee
                        placeholderText:s.dateFormat||"YYYY-MM-DD";readOnly:!(editEnabled || transferDateOnly)
                        Keys.onShortcutOverride:function(event){
                            if((transferDateOnly || manualTransferEditor) && !dirty && (event.matches(StandardKey.Undo) || event.matches(StandardKey.Redo)))
                                event.accepted=true
                        }
                        Keys.onPressed:function(event){
                            if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}
                            else if((transferDateOnly || manualTransferEditor) && !dirty && event.matches(StandardKey.Undo)){undoEdit();event.accepted=true}
                            else if((transferDateOnly || manualTransferEditor) && !dirty && event.matches(StandardKey.Redo)){redoEdit();event.accepted=true}
                        }
                        onAccepted:if(editEnabled || transferDateOnly)saveEditor()
                        onTextEdited:dirty=true
                        Accessible.name:"Transaction date"
                    }
                    CalendarPicker {objectName:"transactionCalendar";workflow:window.workflowBackend;field:editDate;enabled:editEnabled || transferDateOnly;onSelected:function(value){editDate.text=value;dirty=true}}
                    NavigableTextField {id:editPayee;KeyNavigation.tab:editTotal;KeyNavigation.backtab:editDate;objectName:"durablePayee";placeholderText:"Payee";readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:{dirty=true;payeeTouched=true} Layout.fillWidth:true;Accessible.name:"Payee"}
                    NavigableTextField {id:editTotal;selectAllOnFocus:true;onEditingFinished:if(!window.helpFocusSuspended && selected.draft)resolveAmount(editTotal,selected.draft.currencyDefinition);KeyNavigation.tab:editorSplits.count?editorSplits.itemAt(0).categoryField:editMemo;KeyNavigation.backtab:editPayee;objectName:"durableTotal";placeholderText:"Amount";readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:dirty=true;Accessible.name:"Total"}
                }
                Repeater {
                    id:editorSplits
                    model:splitModel
                    RowLayout {
                        Layout.fillWidth:true
                        property alias categoryField: categoryInput
                        property alias amountField: splitAmount
                        required property int index
                        required property string category
                        required property string memo
                        required property string amount
                        Label {visible:window.reportLedger;text:index>=0 && index<splitModel.count && (s.reportRowInfo||{})[selected.batch+":"+selected.ordinal] && ((s.reportRowInfo||{})[selected.batch+":"+selected.ordinal].allocations||[]).indexOf(splitModel.get(index).allocationId)>=0?"●":"";Layout.preferredWidth:12;ToolTip.visible:splitReportHover.hovered;ToolTip.text:"Included in this report cell";HoverHandler {id:splitReportHover}}
                        CategoryCompletion {
                            restoreOnFocusLoss: !window.helpFocusSuspended
                            id:categoryInput;objectName:"splitCategory_"+index
                            popupObjectName:"categoryDropdown_"+index
                            matchesObjectName:"categoryMatches_"+index
                            scrollBarObjectName:"categoryDropdownScrollBar"
                            visible:!!s.categoriesSupported;readOnly:!editEnabled && !originLink(index>=0 && index<splitModel.count?splitModel.get(index).allocationId:"")
                            Layout.preferredWidth:Math.min(categorySelectorWidth,Math.max(120,editorScroll.availableWidth-240))
                            popupPreferredWidth:categorySelectorWidth;placeholderText:"Category"
                            Accessible.name:"Split category"
                            savedText:index>=0 && index<splitModel.count ? (splitModel.get(index).categoryDisplay==="Uncategorized" ? "" : splitModel.get(index).categoryDisplay||"") : ""
                            property bool unresolvedTransfer:category.startsWith("[") && !originLink(index>=0 && index<splitModel.count?splitModel.get(index).allocationId:"")
                            allowUncategorized:true
                            model:sortedCategories((s.categories||[]).concat(s.accountCategories||[]).filter(function(c){
                                return !c.deleted && !c.archived && (c.account
                                    ? c.accountId!==s.accountId && (!selected.newManual || c.currencyDefinition===s.currencyDefinition)
                                    : c.assignable)
                            }))
                            onChoiceAccepted:function(choice) {
                                // Move first so durable acceptance restores the intended next field.
                                if(splitModel.count===1)editMemo.forceActiveFocus()
                                else splitMemo.forceActiveFocus()
                                pickerIndex=index
                                if(choice.account && unresolvedTransfer && !manualTransferEditor)transferCommand("transfer_from_draft",{link:workflow.newIdentity(),destination:choice.accountId,allocation:splitModel.get(index).allocationId})
                                else if(choice.account)chooseAccountDestination(choice.accountId)
                                else chooseCategory(choice.id,choice.path)
                            }
                            onBackwardRequested: {
                                if(index>0)editorSplits.itemAt(index-1).amountField.forceActiveFocus();else editTotal.forceActiveFocus()
                            }
                            onForwardRequested: { if(splitModel.count===1)editMemo.forceActiveFocus(); else splitMemo.forceActiveFocus() }
                            onEscapeRequested:discardEditor()
                            canUndoAssignment:!dirty && !!s.canUndoEdit
                            onUndoAssignmentRequested:undoEdit()
                        }
                        NavigableTextField {visible:!s.categoriesSupported;text:category;placeholderText:"Category";readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:{splitModel.setProperty(index,"category",text);splitModel.setProperty(index,"categoryTouched",true);dirty=true} Accessible.name:"Split category"}
                        NavigableTextField {id:splitMemo;KeyNavigation.backtab:categoryInput;KeyNavigation.tab:splitAmount;objectName:"editSplitMemo_"+index;text:memo;placeholderText:"Split memo";Layout.fillWidth:true;readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:{splitModel.setProperty(index,"memo",text);splitModel.setProperty(index,"memoTouched",true);dirty=true} Accessible.name:"Split memo"}
                        NavigableTextField {id:splitAmount;selectAllOnFocus:true;onEditingFinished:{if(!window.helpFocusSuspended && selected.draft){resolveAmount(splitAmount,selected.draft.currencyDefinition);splitModel.setProperty(index,"amount",text)}} KeyNavigation.backtab:splitMemo;KeyNavigation.tab:index+1<editorSplits.count?editorSplits.itemAt(index+1).categoryField:editMemo;objectName:"editSplitAmount_"+index;text:amount;placeholderText:"Split amount";readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:{splitModel.setProperty(index,"amount",text);if(manualTransferEditor && splitModel.count===1)editTotal.text=text;if(index===automaticSplitIndex){manualSplitAmounts=true;automaticSplitIndex=-1};splitEditMessage="";dirty=true} Accessible.name:"Split amount"}
                        Label {objectName:"splitRemainder_"+index;visible:!manualSplitAmounts && automaticSplitIndex===index;text:"Automatic remainder"}
                        Button {objectName:"removeSplit_"+index;text:"Remove";visible:editEnabled && splitModel.count>1;enabled:splitModel.count>1 && (manualTransferEditor || !category.startsWith("["));onClicked:{if(!enabled || splitModel.count<=1)return;window.removeEditorSplit(index)}}
                    }
                }
                NavigableTextField {id:editMemo;KeyNavigation.backtab:editorSplits.count>1?editorSplits.itemAt(editorSplits.count-1).amountField:editorSplits.count?editorSplits.itemAt(0).categoryField:editTotal;objectName:"durableMemo";visible:!!selected.draft;placeholderText:"Memo";readOnly:!editEnabled;Keys.onPressed:function(event){if(event.key===Qt.Key_Escape){discardEditor();event.accepted=true}}
                    onAccepted:if(editEnabled)saveEditor();onTextEdited:{dirty=true;memoTouched=true} Layout.fillWidth:true;Accessible.name:"Memo"}
                Label {visible:transferDateOnly && dirty;text:"Press Enter to save the date, or Escape to discard your changes.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {visible:!!selected.transferDateLocked;text:"The date is locked while this transfer has a bank match.";wrapMode:Text.Wrap;Layout.fillWidth:true}
                Button {objectName:"editTransferDateOrigin";visible:!!selected.transferDateOrigin && !s.readOnly;text:selected.transferOriginFullyEditable?"Edit original transaction":"Edit date on original transaction";onClicked:showCounterpart(selected.transferDateOrigin,true)}
                RowLayout {
                    visible:editEnabled || (!!s.rulesSupported && !!selected.batch)
                    Button {objectName:"transactionRuleAction";visible:!!s.rulesSupported && !!selected.batch && !selected.newManual;text:"Create rule…";enabled:!workflow.busy && canAddRule && ruleCreateChoices().length>0;onClicked:transactionRuleAction()}
                    Button {objectName:"editTransactionRule";visible:!!s.rulesSupported && !!selected.batch && !selected.newManual;text:"Edit rule…";enabled:!workflow.busy && ruleChoices().length>0;onClicked:editTransactionRule()}
                    Button {objectName:"addSplit";visible:editEnabled;text:"Add split";enabled:splitModel.count<1000;onClicked:{splitModel.append({category:"",memo:"",amount:"0",categoryId:"",bindingRevision:"",allocationId:"",categoryDisplay:"Uncategorized",categoryTouched:true,memoTouched:true,transferAccount:""});dirty=true}}
                    Button {objectName:"saveImportRepair";visible:editEnabled && !!selected.repair;text:"Save repair";enabled:dirty;onClicked:saveEditor()}
                    Button {visible:!!reviewDuplicateRecord && !editor.inlineRow;text:"Close editor";onClicked:guard(function(){editorClosed=true;ledger.forceActiveFocus()})}
                    Label {visible:editEnabled;textFormat:Text.PlainText;text:splitEditMessage!==""?splitEditMessage:dirty?"Press Enter to save, or Escape to discard your changes.":selected.repair || !editor.inlineRow?"":"Saved · double-click the transaction to close";wrapMode:Text.Wrap;Layout.fillWidth:true}
                }
                RowLayout {
                    visible:currentPage==="ledger" && !!selected.editable && !selected.repair && !!window.reviewDuplicateRecord &&
                        selected.batch===window.reviewDuplicateRecord.batch && selected.ordinal===window.reviewDuplicateRecord.ordinal && !s.readOnly
                    Label {textFormat:Text.PlainText;text:selected.decision===0?"Unresolved match":selected.decision===2?(selected.removedDuplicate?"Keep removed: ":"Excluded duplicate: ")+(selected.duplicate||""):"Include as new"}
                    Button {objectName:"includeSeparate";text:"Include as separate transaction";onClicked:guard(function(){workflow.command("decide",{duplicate:false})})}
                    UsableComboBox {id:candidate;objectName:"duplicateCandidate";model:selected.candidates||[];textRole:"label";Layout.fillWidth:true;Accessible.name:"Matching transaction"}
                    Button {objectName:"inspectRemovalHistory";text:"Inspect removal history";visible:candidate.currentIndex>=0 && !!candidate.model[candidate.currentIndex].removed;onClicked:guard(function(){let c=candidate.model[candidate.currentIndex];navigate("history");workflow.command("entry_history",{batch:c.batch,ordinal:c.ordinal})})}
                    Button {objectName:"excludeDuplicate";text:candidate.currentIndex>=0 && candidate.model[candidate.currentIndex].removed?"Keep removed":"Already imported";enabled:candidate.currentIndex>=0;onClicked:guard(function(){let c=candidate.model[candidate.currentIndex];workflow.command("decide",{duplicate:true,batch:c.batch,ordinal:c.ordinal})})}
                }
                Label {
                    visible:!!s.rulesSupported && !!selected.batch && (selected.ruleAssignments||[]).some(c=>!c.available)
                    text:"The rule that assigned this value was deleted.";wrapMode:Text.Wrap;Layout.fillWidth:true
                }
                Label {visible:!!s.rulesSupported && !!selected.ruleMatchError;textFormat:Text.PlainText;text:selected.ruleMatchError||"";color:theme.error;wrapMode:Text.Wrap;Layout.fillWidth:true}
                Label {text:selected.newManual?"New transaction · not saved":"Manually entered";visible:!!selected.manual;textFormat:Text.PlainText}
                CheckBox {
                    id:sourceToggle;objectName:"sourceToggle";text:"Show original imported transaction";enabled:!selected.manual || !!selected.hasImportedOriginal
                    MouseArea {
                        parent:sourceToggle.indicator;anchors.fill:parent
                        onClicked:{sourceToggle.forceActiveFocus();sourceToggle.toggle()}
                    }
                }
                RowLayout {
                    visible:sourceToggle.enabled && sourceToggle.checked;Layout.fillWidth:true;spacing:12
                    Label {objectName:"sourceFormat";text:"Format: "+((selected.sourceFields||[]).find(f=>f.field==="format")||{value:"Unavailable"}).value;textFormat:Text.PlainText}
                    Button {
                        objectName:"restoreImportedValues";text:"Restore imported values"
                        enabled:editEnabled && !selected.manual && (selected.sourceFields||[]).some(f=>f.field==="payee")
                        onClicked:restoreImportedValues()
                    }
                    Item {Layout.fillWidth:true}
                }
                TextArea {objectName:"originalSnippet";visible:sourceToggle.enabled && sourceToggle.checked;text:selected.source||"";readOnly:true;selectByMouse:true;textFormat:TextEdit.PlainText;wrapMode:TextEdit.Wrap;Layout.fillWidth:true;Accessible.name:"Original imported transaction"}

            }
        }
    }
    Dialog {
        id:reviewSourceDialog;objectName:"reviewSourceDialog";title:"Original import source"
        modal:true;anchors.centerIn:parent;width:Math.min(window.width-40,720);height:Math.min(window.height-40,500)
        standardButtons:Dialog.Close
        contentItem:UsableScrollView {
            contentWidth:availableWidth
            TextArea {
                objectName:"reviewSourceText";text:s.reviewSource||"";readOnly:true;selectByMouse:true
                textFormat:TextEdit.PlainText;wrapMode:TextEdit.Wrap;Accessible.name:"Original source"
            }
        }
    }
    function clearLedgerSearch(focusSearch) {
        guard(function() {
            if (focusSearch) search.clearSearch()
            else search.clear()
            query()
        })
    }
    function query(sort, descending) {
        if(workflow.busy) return
        let args={filter:search.text,sort:typeof sort==="number"?sort:(s.sort||0),descending:typeof descending==="boolean"?descending:(s.descending||false),projected:true}
        let change={filter:search.text}
        if(!searchReturn && search.text.length>0) {
            let index=ledger.indexAt(1,ledger.contentY+1)
            let item=ledger.itemAtIndex(index)
            change.start={selection:selected.batch && selected.ordinal!==undefined?{batch:selected.batch,ordinal:selected.ordinal}:{},
                selectionIds:s.selection||[],
                sort:s.sort||0,descending:s.descending||false,projected:s.mode!=="Committed",
                anchor:workflow.rowIdentity(index),offset:item?ledger.contentY-item.y:0,chosen:false}
        } else if(searchReturn && search.text.length===0) {
            change.clear=true
            if(!searchReturn.chosen) {
                args.sort=searchReturn.sort;args.descending=searchReturn.descending;args.projected=searchReturn.projected
                args.restoreSelection=searchReturn.selection
                args.restoreSelectionIds=searchReturn.selectionIds
            }
        }
        pendingSearch=change
        workflow.command("query",args)
    }
}
