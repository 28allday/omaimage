.pragma library

// Stable identities are independent of translated labels and tab positions.
var defaults = [["color", "swatches", "gradients", "patterns", "character", "paragraph", "glyphs", "textstyles"],
    ["properties", "adjustments", "libraries", "tooloptions", "effects"], ["layers", "channels", "paths", "history", "actions", "layercomps"],
    ["navigator", "histogram", "info"]]
function copy(value) { return JSON.parse(JSON.stringify(value)) }
function base() { return {version:1, groups:copy(defaults), active:defaults.map(g => g[0]), floating:[]} }
function home(id) { return defaults.findIndex(g => g.indexOf(id) >= 0) }
function valid(state) {
    if (!state || state.version !== 1 || !Array.isArray(state.groups) || state.groups.length !== 4
        || !Array.isArray(state.active) || state.active.length !== 4 || !Array.isArray(state.floating)) return false
    const seen = new Set()
    function accept(id) { if (home(id) < 0 || seen.has(id)) return false; seen.add(id); return true }
    for (let i=0; i<4; ++i) {
        const group=state.groups[i]
        if (!Array.isArray(group) || !group.every(accept)
            || (group.length ? group.indexOf(state.active[i]) < 0 : state.active[i] !== "")) return false
    }
    for (const row of state.floating) {
        if (!row || !accept(row.id) || !Number.isInteger(row.home) || row.home < 0 || row.home > 3
            || !Number.isInteger(row.index) || row.index < 0 || row.index > defaults.reduce((n,g)=>n+g.length,0) || typeof row.screen !== "string" || row.screen.length > 256) return false
        for (const key of ["x", "y", "width", "height"])
            if (!Number.isInteger(row[key]) || Math.abs(row[key]) > 100000) return false
        if (row.width < 240 || row.height < 180 || row.width > 4000 || row.height > 4000) return false
        if (row.stack !== undefined && (home(row.stack) < 0 || row.stack === row.id)) return false
        if (row.pane !== undefined && row.pane !== 0 && row.pane !== 1) return false
        if (row.chosen !== undefined && typeof row.chosen !== "boolean") return false
        if (row.split !== undefined && (!Number.isFinite(row.split) || row.split < .1 || row.split > .9)) return false
    }
    for (const row of state.floating) {
        const owner=state.floating.find(item => item.id === (row.stack || row.id))
        if (!owner || owner.stack) return false
        const group=members(state,owner.id)
        if (!group.some(item => !item.pane)) return false
        if (row.chosen && group.some(item => item !== row && item.chosen && (item.pane || 0) === (row.pane || 0))) return false
    }
    const legacy=["color","swatches","gradients","patterns","character","paragraph","properties","adjustments","libraries","layers","channels","paths","history","navigator","histogram","info"]
    const previous=defaults.reduce((all,g)=>all.concat(g),[]).filter(id=>id!=="layercomps")
    return seen.size === defaults.reduce((n,g)=>n+g.length,0)
        || (seen.size===previous.length && previous.every(id=>seen.has(id)))
        || (seen.size===16 && legacy.every(id=>seen.has(id)))
}
function remove(state, id) {
    for (let i=0; i<4; ++i) {
        const at=state.groups[i].indexOf(id)
        if (at < 0) continue
        state.groups[i].splice(at,1)
        if (state.active[i] === id) state.active[i]=state.groups[i][Math.min(at,state.groups[i].length-1)] || ""
    }
    const old=state.floating.find(row => row.id === id)
    state.floating=state.floating.filter(row => row.id !== id)
    if (!old) return
    const stack=members(state,old.stack || old.id)
    if (!stack.length) return
    const owner=old.stack || stack[0].id
    const promote=!stack.some(row => !row.pane)
    for (const row of stack) {
        if (row.id === owner) delete row.stack
        else row.stack=owner
        if (promote) row.pane=0
    }
}
function members(state, owner) {
    return state.floating.filter(row => (row.stack || row.id) === owner)
}
function choose(state,id) {
    const active=state.floating.find(row => row.id === id)
    if (!active) return
    for (const row of members(state,active.stack || id))
        if ((row.pane || 0) === (active.pane || 0)) row.chosen=row.id === id
}
function join(state, id, owner, pane) {
    if (home(id) < 0 || (pane !== 0 && pane !== 1)) return null
    const next=copy(state), stack=members(next,owner)
    if (!stack.length) return null
    const group=next.groups.findIndex(g => g.includes(id))
    const old=next.floating.find(row => row.id === id)
    if (group < 0 && !old) return null
    const row=old || Object.assign({},stack[0],{id:id,home:group,index:next.groups[group].indexOf(id)})
    if (!stack.includes(row)) {
        remove(next,id)
        row.stack=owner
        next.floating.push(row)
    }
    row.pane=pane
    choose(next,id)
    return valid(next) ? next : null
}
function move(state, id, group, index) {
    if (home(id) < 0 || !Number.isInteger(group) || group < 0 || group > 3) return null
    const next=copy(state), old=next.groups[group].indexOf(id)
    if (old >= 0 && old < index) --index
    remove(next,id)
    next.groups[group].splice(Math.max(0,Math.min(next.groups[group].length,index)),0,id)
    next.active[group]=id
    return next
}

function normalized(state) {
    if(!valid(state))return null
    const next=copy(state),present=new Set(next.groups.reduce((all,g)=>all.concat(g),[]).concat(next.floating.map(p=>p.id)))
    for(let i=0;i<defaults.length;i++)for(const id of defaults[i])if(!present.has(id))next.groups[i].push(id)
    for(let i=0;i<defaults.length;i++)if(!next.active[i] && next.groups[i].length)next.active[i]=next.groups[i][0]
    return next
}
