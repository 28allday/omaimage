import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "ui"
import "ui/DraftState.js" as DraftState

Popup {
    id: dlg
    objectName: "pressureCurveDialog"
    modal: true; dim: false; focus: true; closePolicy: Popup.NoAutoClose
    padding: 16; width: 540
    x: parent ? Math.round((parent.width-width)/2) : 0
    y: parent ? Math.round((parent.height-height)/2) : 0
    property var curves: [[],[]]
    property int channel: 0
    property int selected: 0
    property string error: ""
    readonly property var points: curves[channel]
    function recoveryState() {
        return {version: 1, curves: curves.map(c => c.map(p => ({x:p.x,y:p.y}))),
            channel: channel, selected: selected, focused: activeFocus,
            input: DraftState.captureInput(contentItem)}
    }
    function validRecoveryState(state) {
        if (!state || state.version !== 1 || !Array.isArray(state.curves) || state.curves.length !== 2
            || !DraftState.integer(state.channel, 0, 1) || typeof state.focused !== "boolean"
            || !DraftState.validInput(state.input) || !DraftState.hasInput(contentItem, state.input)) return false
        for (const curve of state.curves) {
            if (!Array.isArray(curve) || curve.length < 2 || curve.length > 17) return false
            for (let i = 0; i < curve.length; ++i) {
                const p = curve[i]
                if (!p || typeof p.x !== "number" || typeof p.y !== "number"
                    || !Number.isFinite(p.x) || !Number.isFinite(p.y) || p.x < 0 || p.x > 1 || p.y < 0 || p.y > 1
                    || (i === 0 && p.x !== 0) || (i === curve.length - 1 && p.x !== 1)
                    || (i > 0 && p.x - curve[i-1].x < .001)) return false
            }
        }
        if (!DraftState.integer(state.selected, 0, state.curves[state.channel].length - 1)) return false
        return state.input === null || state.input.key !== "pressureCurveX/valueInput"
            || (state.selected > 0 && state.selected < state.curves[state.channel].length - 1)
    }
    function restoreRecoveryState(state) {
        try { state = JSON.parse(JSON.stringify(state)) } catch (error) { return false }
        if (visible || !validRecoveryState(state)) return false
        curves = state.curves.map(c => c.map(p => ({x:p.x,y:p.y})))
        channel = state.channel; selected = state.selected; error = ""
        open(); graph.requestPaint()
        if (state.focused && state.input === null) { DraftState.finishInput(contentItem); forceActiveFocus() }
        return DraftState.restoreInput(contentItem, state.input)
    }
    function show() {
        curves=[Engine.brushSizeCurve.map(p => ({x:p.x,y:p.y})),Engine.brushOpacityCurve.map(p => ({x:p.x,y:p.y}))]
        channel=0;selected=0;error="";open();graph.requestPaint()
    }
    function replace(p) { const c=curves.slice();c[channel]=p;curves=c;graph.requestPaint() }
    function move(x,y) {
        if(!points.length)return
        const p=points.map(v => ({x:v.x,y:v.y}))
        const lo=selected===0 ? 0 : p[selected-1].x+.005
        const hi=selected===p.length-1 ? 1 : p[selected+1].x-.005
        p[selected]={x:selected===0 ? 0 : selected===p.length-1 ? 1 : Math.max(lo,Math.min(hi,x)),y:Math.max(0,Math.min(1,y))}
        replace(p)
    }
    function preset(kind) {
        selected=0
        replace(kind===0 ? [{x:0,y:0},{x:1,y:1}] : [{x:0,y:0},{x:.25,y:kind===1 ? .55 : .08},{x:.75,y:kind===1 ? .92 : .45},{x:1,y:1}])
    }
    function apply() {
        DraftState.finishInput(dlg.contentItem)
        dlg.forceActiveFocus()
        if(Engine.setPressureCurves(curves[0],curves[1]))close()
        else error=qsTr("Keep points in pressure order, between 0 and 100%.")
    }
    background: Rectangle { color: Theme.panelBg;radius: Theme.rPanel;border.color: Theme.borderStrong }
    contentItem: ColumnLayout {
        spacing: 10
        Keys.onEscapePressed: dlg.close()
        Text { text: qsTr("Pressure Curves");color: Theme.textPrimary;font.pixelSize: Theme.fsBase;font.bold: true }
        Text { Layout.fillWidth: true;text: qsTr("Click to add a point, then drag to shape the response. Size and opacity have independent curves.");wrapMode: Text.WordWrap;color: Theme.textMuted;font.pixelSize: Theme.fsLabel }
        RowLayout {
            DarkCombo {
                objectName: "pressureCurveChannel";Layout.preferredWidth: 160
                model: [qsTr("Size"),qsTr("Opacity")];currentIndex: dlg.channel
                onActivated: i => {dlg.channel=i;dlg.selected=0;currentIndex=Qt.binding(() => dlg.channel);graph.requestPaint()}
            }
            Item { Layout.fillWidth: true }
            DlgButton { objectName: "pressureCurveLinear";label: qsTr("Linear");onClicked: dlg.preset(0) }
            DlgButton { objectName: "pressureCurveSoft";label: qsTr("Soft");onClicked: dlg.preset(1) }
            DlgButton { objectName: "pressureCurveFirm";label: qsTr("Firm");onClicked: dlg.preset(2) }
        }
        Canvas {
            id: graph
            objectName: "pressureCurveGraph"
            Layout.fillWidth: true;Layout.preferredHeight: 260
            readonly property real margin: 24
            function gx(x) { return margin+x*(width-2*margin) }
            function gy(y) { return height-margin-y*(height-2*margin) }
            onWidthChanged: requestPaint()
            onPaint: {
                const c=getContext("2d");c.reset();c.fillStyle=Theme.controlBg;c.fillRect(0,0,width,height)
                c.strokeStyle=Theme.border;c.lineWidth=1
                for(let i=0;i<=4;i++) {c.beginPath();c.moveTo(gx(i/4),gy(0));c.lineTo(gx(i/4),gy(1));c.moveTo(gx(0),gy(i/4));c.lineTo(gx(1),gy(i/4));c.stroke()}
                c.strokeStyle=Theme.accent;c.lineWidth=2;c.beginPath()
                dlg.points.forEach((p,i) => {if(i===0)c.moveTo(gx(p.x),gy(p.y));else c.lineTo(gx(p.x),gy(p.y))});c.stroke()
                dlg.points.forEach((p,i) => {c.beginPath();c.arc(gx(p.x),gy(p.y),i===dlg.selected ? 6 : 4,0,Math.PI*2);c.fillStyle=i===dlg.selected ? Theme.textPrimary : Theme.accent;c.fill()})
                c.fillStyle=Theme.textMuted;c.font="10px sans-serif";c.fillText("0",8,height-8);c.fillText("100%",width-38,height-8);c.fillText("100%",3,12)
            }
            MouseArea {
                anchors.fill: parent
                onPressed: mouse => {
                    graph.forceActiveFocus()
                    let best=-1,dist=14
                    dlg.points.forEach((p,i) => {const d=Math.hypot(graph.gx(p.x)-mouse.x,graph.gy(p.y)-mouse.y);if(d<dist){best=i;dist=d}})
                    if(best<0 && dlg.points.length<17) {
                        const x=Math.max(.005,Math.min(.995,(mouse.x-graph.margin)/(graph.width-2*graph.margin)))
                        if(dlg.points.some(p => Math.abs(p.x-x)<.005))return
                        const p=dlg.points.slice();p.push({x:x,y:Math.max(0,Math.min(1,(graph.height-graph.margin-mouse.y)/(graph.height-2*graph.margin)))})
                        p.sort((a,b) => a.x-b.x);best=p.findIndex(v => v.x===x);dlg.replace(p)
                    }
                    if(best>=0)dlg.selected=best;graph.requestPaint()
                }
                onPositionChanged: mouse => {if(pressed)dlg.move((mouse.x-graph.margin)/(graph.width-2*graph.margin),(graph.height-graph.margin-mouse.y)/(graph.height-2*graph.margin))}
            }
        }
        RowLayout {
            Text { text: qsTr("Pressure");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "pressureCurveX";Layout.preferredWidth: 80;from: 0;to: 100;decimals: 1;suffix: "%";label: qsTr("Point pressure")
                enabled: dlg.selected>0 && dlg.selected<dlg.points.length-1
                value: dlg.points.length ? dlg.points[dlg.selected].x*100 : 0
                onEdited: v => dlg.move(v/100,dlg.points[dlg.selected].y)
            }
            Text { text: qsTr("Response");color: Theme.textSecondary;font.pixelSize: Theme.fsLabel }
            ValueField {
                objectName: "pressureCurveY";Layout.preferredWidth: 80;from: 0;to: 100;decimals: 1;suffix: "%";label: qsTr("Point response")
                value: dlg.points.length ? dlg.points[dlg.selected].y*100 : 0
                onEdited: v => dlg.move(dlg.points[dlg.selected].x,v/100)
            }
            Item { Layout.fillWidth: true }
            DlgButton {
                objectName: "pressureCurveRemove";label: qsTr("Remove point");enabled: dlg.selected>0 && dlg.selected<dlg.points.length-1
                onClicked: {const p=dlg.points.slice();p.splice(dlg.selected,1);dlg.selected=Math.max(0,dlg.selected-1);dlg.replace(p)}
            }
        }
        Text { Layout.fillWidth: true;wrapMode: Text.WordWrap;text: qsTr("Horizontal: pen pressure. Vertical: response. Minimum size is applied after the size curve. Dynamics and the chosen pressure outputs must be enabled to use these curves.");color: Theme.textMuted;font.pixelSize: Theme.fsLabel }
        Text { visible: dlg.error.length>0;text: dlg.error;color: Theme.danger;font.pixelSize: Theme.fsLabel }
        RowLayout {
            Layout.fillWidth: true;Item { Layout.fillWidth: true }
            DlgButton { objectName: "pressureCurveCancel";label: qsTr("Cancel");onClicked: dlg.close() }
            DlgButton { objectName: "pressureCurveApply";label: qsTr("Apply");primary: true;onClicked: dlg.apply() }
        }
    }
}
