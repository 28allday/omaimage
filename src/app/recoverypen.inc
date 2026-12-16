namespace {
bool penInteger(const QJsonValue &value,int low,int high) {
    return value.isDouble() && value.toDouble()==value.toInt(-1) && value.toInt(-1)>=low && value.toInt(-1)<=high;
}
// A pen capsule describes the pen's own state, not the artwork: the anchors
// themselves ride along inside the document snapshot. Bounds are generous
// enough for real paths and tight enough that a damaged manifest is refused.
bool validPenState(const QJsonObject &state,int document,const QString &revision) {
    const auto native=state["native"].toObject();
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    const int strokes=native["strokes"].toInt(-1);
    if(state["version"].toInt()!=1 ||
       (state.keys()!=QStringList{"native","open","version"} && state.keys()!=QStringList{"native","open","selected","version"}) ||
       native.keys()!=QStringList{"anchors","digest","document","path","revision","strokes"} ||
       !penInteger(native["document"],0,INT_MAX) || native["document"].toInt()!=document ||
       native["revision"].toString()!=revision || !digits.match(revision).hasMatch() ||
       !penInteger(native["strokes"],1,1<<20) || !penInteger(native["anchors"],1,1<<22) ||
       !digestText.match(native["digest"].toString()).hasMatch() ||
       !native["path"].isArray() || native["path"].toArray().isEmpty() || native["path"].toArray().size()>128 ||
       !penInteger(state["open"],-1,strokes-1))return false;
    for(const auto &index:native["path"].toArray())if(!penInteger(index,0,INT_MAX))return false;
    if(!state.contains("selected"))
        // Nothing open and nothing selected is not unfinished work; it would
        // restore a pen that the user had already put down.
        return state["open"].toInt()>=0;
    const auto selected=state["selected"].toObject();
    return selected.keys()==QStringList{"anchor","stroke"} &&
        penInteger(selected["stroke"],0,strokes-1) && penInteger(selected["anchor"],0,native["anchors"].toInt()-1);
}
}

// The capsule doubles as its own lifetime token: any press, drag, undo or
// deselection changes the digest, the open stroke or the selection.
QString SessionRecovery::penToken() const {
    const auto state=penState();
    return state.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
}
QJsonObject SessionRecovery::penState() const {
    const int current=oma_docs_current();
    int indexes[128];const int depth=oma_pen_index_path(indexes,128);
    int anchors=0;const int strokes=oma_pen_stroke_count(&anchors);
    int selStroke=-1,selAnchor=-1;
    const bool selected=oma_pen_selected_index(&selStroke,&selAnchor)!=0;
    const int open=oma_pen_open_stroke();
    char digest[65]={};
    if(current<0 || depth<1 || strokes<1 || anchors<1 || (open<0 && !selected) ||
       oma_pen_geometry_digest(digest,sizeof digest))return {};
    QJsonArray path;for(int i=0;i<depth;++i)path.append(indexes[i]);
    QJsonObject state{{"version",1},{"open",open},
        {"native",QJsonObject{{"document",oma_docs_id(current)},{"revision",QString::number(oma_docs_revision(current))},
            {"path",path},{"strokes",strokes},{"anchors",anchors},{"digest",QString::fromLatin1(digest)}}}};
    if(selected)state["selected"]=QJsonObject{{"anchor",selAnchor},{"stroke",selStroke}};
    return state;
}
QJsonObject SessionRecovery::penUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current())return {};
    // Raising the text tool ends the pen's open stroke and clears its
    // selection, so the two can never be pending together. Restoring both
    // would be impossible; treat an open editor as proof there is no pen.
    if(oma_text_edit_hidden()>=0)return {};
    // A press whose handles are still being pulled has no settled geometry.
    if(oma_pen_dragging())
        {error=tr("Finish the current pen interaction before copying the unfinished path.");return {};}
    const auto state=penState();
    if(state.isEmpty())return {};
    if(!validPenState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The unfinished path could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentPenRecord(QJsonObject record) const {
    if(record.contains("pen") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       QString::fromUtf8(QJsonDocument(record["pen"].toObject()).toJson(QJsonDocument::Compact))!=penToken()))record.remove("pen");
    return record;
}
// Bind the pen back onto the reloaded path, then prove the reloaded geometry
// is the geometry that was captured. The digest is taken at the PSD path
// records' 8.24 fixed-point precision, which the snapshot keeps exactly.
bool SessionRecovery::restorePen(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    // Raise the pen through the application first: leaving the pen tool ends
    // an open stroke and clears the selection, so a later tool switch would
    // undo exactly what is being restored here.
    if(!m_penTool || !m_penTool()) {
        error=tr("The pen tool is unavailable, so the unfinished path could not be restored. The earlier session has been kept.");return false;
    }
    const auto native=state["native"].toObject();
    const auto path=native["path"].toArray();int indexes[128];
    for(int i=0;i<path.size() && i<128;++i)indexes[i]=path[i].toInt();
    const auto selected=state["selected"].toObject();
    if(oma_pen_rebind(indexes,path.size(),state["open"].toInt(-1),
                      state.contains("selected") ? selected["stroke"].toInt(-1) : -1,
                      state.contains("selected") ? selected["anchor"].toInt(-1) : -1)) {
        error=tr("The unfinished path could not be restored. The earlier session has been kept.");return false;
    }
    int anchors=0;char digest[65]={};
    if(oma_pen_stroke_count(&anchors)!=native["strokes"].toInt() || anchors!=native["anchors"].toInt() ||
       oma_pen_geometry_digest(digest,sizeof digest) || QString::fromLatin1(digest)!=native["digest"].toString() ||
       oma_pen_open_stroke()!=state["open"].toInt()) {
        rollbackPen();
        error=tr("The unfinished path does not match its document snapshot. The earlier session has been kept.");return false;
    }
    return true;
}
void SessionRecovery::rollbackPen() {
    oma_pen_reset();
}
