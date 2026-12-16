.pragma library
.import "PanelLayout.js" as Panels

function copy(value) { return JSON.parse(JSON.stringify(value)) }
function integer(value, low, high) { return Number.isInteger(value) && value >= low && value <= high }
function validShares(colour, properties) {
    return Number.isFinite(colour) && Number.isFinite(properties)
        && colour > 0 && properties > 0 && colour + properties < 1
}
function valid(state) {
    if (!state || state.version !== 1 || !state.panels || Array.isArray(state)) return false
    for (const key of ["toolsVisible", "panelsVisible", "optionsVisible", "rulersVisible", "twoColumns"])
        if (typeof state[key] !== "boolean") return false
    const p = state.panels
    return integer(state.rightWidth, 160, 800)
        && integer(p.colour, 0, Panels.defaults[0].length-1) && integer(p.properties, 0, Panels.defaults[1].length-1) && integer(p.layers, 0, Panels.defaults[2].length-1)
        && integer(p.resources, 0, 3) && integer(p.navigator, 0, 2)
        && (p.docking === undefined || Panels.valid(p.docking))
        && validShares(p.colourShare, p.propertiesShare)
}
function name(value) { return typeof value === "string" ? value.trim() : "" }
function validName(value) { return value.length > 0 && value.length <= 48 && !/[\x00-\x1f\x7f]/.test(value) }
function base() {
    return {version:1, toolsVisible:true, panelsVisible:true, optionsVisible:true, rulersVisible:true,
        twoColumns:false, rightWidth:320,
        panels:{colour:0, properties:0, layers:0, resources:0, navigator:0, colourShare:0.34, propertiesShare:0.30}}
}
