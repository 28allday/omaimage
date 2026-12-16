import QtQuick
import "ui/DraftState.js" as DraftState

// Independent text controls. Native text and formatting live in the matching
// XCF; this capsule keeps caret direction and one unfinished numeric field.
QtObject {
    required property var editor
    required property var barRoot
    required property var dockRoot
    property var dockRoots: [dockRoot]
    readonly property var numericKeys: ["textBarSize/valueInput", "textBarWidth/valueInput", "textBarHeight/valueInput",
        "textPanelSize/valueInput", "textPanelTracking/valueInput", "textPanelLeading/valueInput",
        "textPanelWidth/valueInput", "textPanelHeight/valueInput", "textPanelBaseline/valueInput", "textPanelIndent/valueInput"]

    function fields() { return dockRoots.reduce((all,root) => all.concat(DraftState.inputs(root,"",[])), DraftState.inputs(barRoot,"",[])) }
    function capture() {
        const native = Engine.textRecoveryIdentity()
        if (!Engine.textEditing || !native.path || editor.boxDragging || DraftState.composing(editor)
            || editor.text !== Engine.textString) return null
        const state = {version:2, native:native, focused:editor.activeFocus, input:null, typing:Typography.draft(),
            caret:{cursor:editor.cursorPosition, start:editor.selectionStart, end:editor.selectionEnd}}
        for (const field of fields()) {
            const input = field.item
            if (!input.activeFocus) continue
            if (DraftState.composing(input)) return null
            if (field.key !== "textContentInput" && numericKeys.indexOf(field.key) < 0) return null
            state.input = {key:field.key, text:input.text, cursor:input.cursorPosition,
                start:input.selectionStart, end:input.selectionEnd, edited:input.hasEdit === true, cancelled:input.cancelEdit === true}
            state.focused = true
        }
        if (dockRoot.pendingInput) { state.input=JSON.parse(JSON.stringify(dockRoot.pendingInput.state)); state.focused=true }
        return valid(state) ? state : null
    }
    function valid(state) {
        if (!state || Object.keys(state).sort().join(",") !== (state.version === 2 ? "caret,focused,input,native,typing,version" : "caret,focused,input,native,version")
            || (state.version !== 1 && state.version !== 2) || (state.version === 2 && !Typography.validDraft(state.typing)) || typeof state.focused !== "boolean" || !state.native || Array.isArray(state.native) || !Engine.textRecoveryMatches(state.native)
            || !state.caret || Object.keys(state.caret).sort().join(",") !== "cursor,end,start") return false
        const c=state.caret, n=state.native.length
        if (!DraftState.integer(c.cursor,0,n) || !DraftState.integer(c.start,0,n) || !DraftState.integer(c.end,c.start,n)
            || (c.cursor !== c.start && c.cursor !== c.end) || !DraftState.validInput(state.input)) return false
        if (state.input === null) return true
        const input=state.input
        if (!state.focused || Object.keys(input).sort().join(",") !== "cancelled,cursor,edited,end,key,start,text"
            || (input.cursor !== input.start && input.cursor !== input.end)) return false
        if (input.key === "textContentInput")
            return input.text.split("↵").join("\n") === Engine.textRecoveryContent(state.native) && !input.edited && !input.cancelled
        return numericKeys.indexOf(input.key) >= 0 && fields().some(field => field.key === input.key)
    }
    function restore(state) {
        try { state=JSON.parse(JSON.stringify(state)) } catch(error) { return false }
        if (Engine.textEditing || !valid(state)) return false
        if (!Engine.textRecoveryResume(state.native)) return false
        editor.sync()
        const c=state.caret
        editor.cursorPosition=c.cursor
        if (c.start !== c.end) editor.select(c.cursor === c.start ? c.end : c.start, c.cursor)
        if (state.version === 2 && !Typography.restoreDraft(state.typing)) { Engine.textEditFinished(); return false }
        if (state.input === null) {
            if (state.focused) editor.forceActiveFocus()
            return true
        }
        const root=state.input.key.startsWith("textPanel") ? dockRoots.find(root => DraftState.hasInput(root,state.input)) : barRoot
        const restored=state.input.key.startsWith("textPanel") ? dockRoot.restoreDraftInput(state.input) : DraftState.restoreInput(root,state.input)
        if (!restored) { Engine.textEditFinished(); return false }
        return true
    }
    function cancel() {
        dockRoot.pendingInput=null
        for (const field of fields()) {
            const input=field.item
            if (!input.activeFocus) continue
            if (input.cancelEdit !== undefined) input.cancelEdit=true
            input.focus=false
        }
        editor.focus=false
        Engine.textEditFinished()
    }
}
