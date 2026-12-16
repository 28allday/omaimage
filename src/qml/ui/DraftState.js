.pragma library

// Read the visual tree without moving focus: ValueField commits on focus loss.
// Only the focused text input can hold text that differs from its model value.
function inputs(item, owner, result) {
    if (!item) return result
    const name = item.objectName || ""
    const key = name === "valueInput" || name === "numberInput" ? owner + "/" + name : name
    if (key && item.cursorPosition !== undefined && typeof item.select === "function")
        result.push({key: key, item: item})
    const next = name && name !== "valueInput" && name !== "numberInput" ? name : owner
    const children = item.children || []
    for (let i = 0; i < children.length; ++i) inputs(children[i], next, result)
    return result
}

// Fcitx can clear the entire preedit on Escape but leave the Qt
// inputMethodComposing flag set. Only unfinished text blocks recovery.
function composing(input) {
    return input.preeditText === undefined ? !!input.inputMethodComposing : input.preeditText.length > 0
}

function captureInput(root) {
    const fields = inputs(root, "", [])
    for (let i = 0; i < fields.length; ++i) {
        const input = fields[i].item
        if (!input.activeFocus) continue
        return {key: fields[i].key, text: input.text, cursor: input.cursorPosition,
                start: input.selectionStart, end: input.selectionEnd,
                edited: input.hasEdit === true, cancelled: input.cancelEdit === true}
    }
    return null
}

function integer(value, low, high) {
    return Number.isInteger(value) && value >= low && value <= high
}
function validInput(input) {
    return input === null || (input && typeof input.key === "string" && input.key.length <= 128
        && typeof input.text === "string" && input.text.length <= 16384
        && integer(input.cursor, 0, input.text.length) && integer(input.start, 0, input.text.length)
        && integer(input.end, input.start, input.text.length)
        && typeof input.edited === "boolean" && typeof input.cancelled === "boolean")
}
function valid(state) {
    return state && typeof state.name === "string" && state.name.length <= 16384
        && typeof state.focused === "boolean" && validInput(state.input)
}
function capture(dialog, name) {
    return {name: name.text, focused: dialog.activeFocus, input: captureInput(dialog.contentItem)}
}
function hasInput(root, state) {
    return state === null || inputs(root, "", []).some(field => field.key === state.key)
}
function finishInput(root) {
    const fields = inputs(root, "", [])
    for (let i = 0; i < fields.length; ++i)
        if (fields[i].item.activeFocus) fields[i].item.focus = false
}
function restoreInput(root, state) {
    if (state === null) return true
    if (!validInput(state)) return false
    const fields = inputs(root, "", [])
    for (let i = 0; i < fields.length; ++i) {
        const field = fields[i]
        if (field.key !== state.key || !field.item.enabled || !field.item.visible) continue
        const input = field.item
        // Entering ValueField resets its text and edit flags; restore after it.
        input.forceActiveFocus()
        input.text = state.text
        if (input.hasEdit !== undefined) input.hasEdit = state.edited
        if (input.cancelEdit !== undefined) input.cancelEdit = state.cancelled
        input.cursorPosition = state.cursor
        if (state.start !== state.end) {
            if (state.cursor === state.start) input.select(state.end, state.start)
            else input.select(state.start, state.end)
        }
        return true
    }
    return false
}
