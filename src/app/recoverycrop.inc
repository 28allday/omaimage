#include <vector>
#include <cmath>
namespace {
bool cropNumber(const QJsonValue &value,double low,double high) {
    return value.isDouble() && std::isfinite(value.toDouble()) && value.toDouble()>=low && value.toDouble()<=high;
}
// A pending crop lives in an upstream tool widget, not in the image, so the
// snapshot cannot carry it. The rectangle is the whole of the unfinished
// work; the tool's options are ordinary settings and persist on their own.
// A pending polygon selection is the vertices placed so far. Bounded well
// above any plausible hand-drawn outline and well below anything that could
// bloat a manifest.
constexpr int maximumPolygonPoints=4096;
bool validPolygonState(const QJsonObject &state,int document,const QString &revision) {
    const auto native=state["native"].toObject();
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    constexpr double limit=1e6;
    if(state["version"].toInt()!=1 || state.keys()!=QStringList{"native","points","tool","version"} ||
       native.keys()!=QStringList{"document","revision","stack"} ||
       !native["document"].isDouble() || native["document"].toInt(-1)!=document ||
       native["revision"].toString()!=revision || !digits.match(revision).hasMatch() ||
       native["stack"].toInt(-1)!=1 || (state["tool"].toInt(-1)!=OMA_TOOL_LASSO && state["tool"].toInt(-1)!=OMA_TOOL_MAGNETIC) ||
       !state["points"].isArray() || state["points"].toArray().isEmpty() ||
       state["points"].toArray().size()>maximumPolygonPoints)return false;
    for(const auto &v:state["points"].toArray()) {
        if(!v.isArray() || v.toArray().size()!=2)return false;
        for(const auto &c:v.toArray())
            if(!c.isDouble() || !std::isfinite(c.toDouble()) || std::abs(c.toDouble())>limit)return false;
    }
    return true;
}
// A pending transform is the grid's TransInfo: 17 doubles whose meaning is
// the specific tool's own, so the tool travels with them and a restore into
// a different one is refused.
bool validTransformState(const QJsonObject &state,int document,const QString &revision) {
    const auto native=state["native"].toObject();
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    static const QSet<int> tools{12,13,14,15,28}; // free transform, scale, rotate, perspective, handle
    const bool selection=state["version"].toInt()==2 && state["target"].toString()=="selection";
    const bool schema=selection ? state.keys()==QStringList{"info","layer","native","target","tool","version"}
        : state["version"].toInt()==1 && state.keys()==QStringList{"info","layer","native","tool","version"};
    if(!schema ||
       native.keys()!=QStringList{"document","revision","stack"} ||
       !state["layer"].isArray() || state["layer"].toArray().isEmpty() || state["layer"].toArray().size()>128 ||
       !native["document"].isDouble() || native["document"].toInt(-1)!=document ||
       native["revision"].toString()!=revision || !digits.match(revision).hasMatch() ||
       native["stack"].toInt(-1)!=1 || !tools.contains(state["tool"].toInt(-1)) ||
       !state["info"].isArray() || state["info"].toArray().size()!=OMA_TS_TRANS_INFO)return false;
    for(const auto &v:state["info"].toArray())
        if(!v.isDouble() || !std::isfinite(v.toDouble()) || std::abs(v.toDouble())>1e9)return false;
    for(const auto &v:state["layer"].toArray())
        if(!v.isDouble() || v.toDouble()!=v.toInt(-1) || v.toInt(-1)<0)return false;
    return true;
}
bool validCropState(const QJsonObject &state,int document,const QString &revision) {
    const auto native=state["native"].toObject();
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    constexpr double limit=1e6;
    if(state["version"].toInt()!=1 || state.keys()!=QStringList{"native","rect","version"} ||
       native.keys()!=QStringList{"document","revision","stack"} ||
       !native["document"].isDouble() || native["document"].toInt(-1)!=document ||
       native["revision"].toString()!=revision || !digits.match(revision).hasMatch() ||
       native["stack"].toInt(-1)!=1 || // the tool stack owns crop; there is no direct path
       !state["rect"].isArray() || state["rect"].toArray().size()!=4)return false;
    const auto rect=state["rect"].toArray();
    for(const auto &v:rect)if(!cropNumber(v,-limit,limit))return false;
    return rect[2].toDouble()>rect[0].toDouble() && rect[3].toDouble()>rect[1].toDouble();
}
}

QString SessionRecovery::cropToken() const {
    const auto state=cropState();
    return state.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
}
QJsonObject SessionRecovery::cropState() const {
    const int current=oma_docs_current();
    double x1=0,y1=0,x2=0,y2=0;
    if(current<0 || oma_ts_pending_kind()!=OMA_TS_PENDING_CROP || oma_ts_crop_get(&x1,&y1,&x2,&y2))return {};
    if(!(x2>x1) || !(y2>y1))return {};
    return QJsonObject{{"version",1},{"rect",QJsonArray{x1,y1,x2,y2}},
        {"native",QJsonObject{{"document",oma_docs_id(current)},
            {"revision",QString::number(oma_docs_revision(current))},{"stack",1}}}};
}
QJsonObject SessionRecovery::cropUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current())return {};
    // A drag still in progress has no settled rectangle.
    if(oma_ts_pending_kind()==OMA_TS_PENDING_DRAG)
        {error=tr("Finish the current canvas drag before copying the unfinished crop.");return {};}
    const auto state=cropState();
    if(state.isEmpty())return {};
    if(!validCropState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The unfinished crop could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentCropRecord(QJsonObject record) const {
    if(record.contains("crop") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       QString::fromUtf8(QJsonDocument(record["crop"].toObject()).toJson(QJsonDocument::Compact))!=cropToken()))record.remove("crop");
    return record;
}
bool SessionRecovery::restoreCrop(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    // The crop tool exists only on the tool stack; without it there is
    // nothing to restore into and saying so beats a silent no-op.
    if(!oma_ts_enabled()) {
        error=tr("The crop tool is unavailable in this session, so the unfinished crop could not be restored. The earlier session has been kept.");return false;
    }
    if(!m_cropTool || !m_cropTool()) {
        error=tr("The crop tool could not be selected, so the unfinished crop was not restored. The earlier session has been kept.");return false;
    }
    const auto rect=state["rect"].toArray();
    if(const int code=oma_ts_crop_restore(rect[0].toDouble(),rect[1].toDouble(),rect[2].toDouble(),rect[3].toDouble())) {
        error=tr("The unfinished crop could not be restored (step %1). The earlier session has been kept.").arg(code);return false;
    }
    double x1=0,y1=0,x2=0,y2=0;
    // The rectangle tool works in doubles but snaps to its own precision, so
    // compare at pixel resolution rather than demanding bit equality.
    const bool read=oma_ts_crop_get(&x1,&y1,&x2,&y2)==0;
    const double slack=0.5;
    if(!read || std::abs(x1-rect[0].toDouble())>slack || std::abs(y1-rect[1].toDouble())>slack ||
       std::abs(x2-rect[2].toDouble())>slack || std::abs(y2-rect[3].toDouble())>slack) {
        rollbackCrop();
        error=tr("The restored crop does not match its document snapshot (wanted %1,%2..%3,%4; got %5,%6..%7,%8). The earlier session has been kept.")
            .arg(rect[0].toDouble()).arg(rect[1].toDouble()).arg(rect[2].toDouble()).arg(rect[3].toDouble())
            .arg(read ? x1 : -1).arg(read ? y1 : -1).arg(read ? x2 : -1).arg(read ? y2 : -1);
        return false;
    }
    return true;
}
QString SessionRecovery::transformToken() const {
    const auto state=transformState();
    return state.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
}
QJsonObject SessionRecovery::transformState() const {
    const int current=oma_docs_current();
    double info[OMA_TS_TRANS_INFO]={};int tool=-1;
    if(current<0 || oma_ts_transform_get(info,OMA_TS_TRANS_INFO,&tool)!=OMA_TS_TRANS_INFO || tool<0)return {};
    // A transform acts on the selected layer, so which layer that is belongs
    // in the capsule: restoring the numbers onto a different layer would be
    // worse than not restoring at all.
    int indexes[128];const int depth=oma_layer_index_path(oma_layer_selected_id(),indexes,128);
    if(depth<1)return {};
    QJsonArray layer;for(int i=0;i<depth;++i)layer.append(indexes[i]);
    QJsonArray values;for(double v:info)values.append(v);
    QJsonObject state{{"version",1},{"tool",tool},{"info",values},{"layer",layer},
        {"native",QJsonObject{{"document",oma_docs_id(current)},
            {"revision",QString::number(oma_docs_revision(current))},{"stack",1}}}};
    // Older capsules always transform pixels. Selection transforms need an
    // explicit target so restoring can never apply their grid to a layer.
    if(oma_ts_transform_selection()) {state["version"]=2;state["target"]="selection";}
    return state;
}
QJsonObject SessionRecovery::transformUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current())return {};
    if(oma_ts_pending_kind()==OMA_TS_PENDING_DRAG)
        {error=tr("Finish the current canvas drag before copying the unfinished transform.");return {};}
    const auto state=transformState();
    if(state.isEmpty())return {};
    if(!validTransformState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The unfinished transform could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentTransformRecord(QJsonObject record) const {
    if(record.contains("transform") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       QString::fromUtf8(QJsonDocument(record["transform"].toObject()).toJson(QJsonDocument::Compact))!=transformToken()))record.remove("transform");
    return record;
}
bool SessionRecovery::restoreTransform(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    if(!oma_ts_enabled()) {
        error=tr("Transform tools are unavailable in this session, so the unfinished transform could not be restored. The earlier session has been kept.");return false;
    }
    if(!m_transformTool || !m_transformTool(state["tool"].toInt())) {
        error=tr("The transform tool could not be selected, so the unfinished transform was not restored. The earlier session has been kept.");return false;
    }
    // Select the layer the transform belonged to first: the tool refuses to
    // start without a selected drawable, and starting it on the wrong one
    // would restore the numbers onto the wrong pixels.
    const auto path=state["layer"].toArray();int indexes[128];
    for(int i=0;i<path.size() && i<128;++i)indexes[i]=path[i].toInt();
    const int layer=oma_layer_from_index_path(indexes,path.size());
    if(layer<0 || oma_layer_select(layer)) {
        error=tr("The layer the transform belonged to is no longer there. The earlier session has been kept.");return false;
    }
    const auto values=state["info"].toArray();
    double info[OMA_TS_TRANS_INFO]={};
    for(int i=0;i<OMA_TS_TRANS_INFO && i<values.size();++i)info[i]=values[i].toDouble();
    char why[512]={};
    const bool selection=state["target"].toString()=="selection";
    if(const int code=oma_ts_transform_restore_target(state["tool"].toInt(),info,OMA_TS_TRANS_INFO,selection,why,sizeof why)) {
        const QString detail=QString::fromUtf8(why);
        error=detail.isEmpty()
            ? tr("The unfinished transform could not be restored (step %1). The earlier session has been kept.").arg(code)
            : tr("The unfinished transform could not be restored: %1. The earlier session has been kept.").arg(detail);
        return false;
    }
    // The tool recomputes from the numbers, so compare the numbers.
    double back[OMA_TS_TRANS_INFO]={};int tool=-1;
    const bool read=oma_ts_transform_get(back,OMA_TS_TRANS_INFO,&tool)==OMA_TS_TRANS_INFO;
    if(!read || tool!=state["tool"].toInt() || bool(oma_ts_transform_selection())!=selection)
        {rollbackTransform();error=tr("The restored transform does not match its document snapshot. The earlier session has been kept.");return false;}
    for(int i=0;i<OMA_TS_TRANS_INFO;++i)if(std::abs(back[i]-info[i])>1e-6) {
        rollbackTransform();
        error=tr("The restored transform does not match its document snapshot (value %1). The earlier session has been kept.").arg(i);
        return false;
    }
    return true;
}
void SessionRecovery::rollbackTransform() {
    if(oma_ts_enabled() && oma_ts_pending_kind()==OMA_TS_PENDING_TRANSFORM)
        oma_ts_key(1,OMA_TS_KEY_ESCAPE,0);
}
QString SessionRecovery::polygonToken() const {
    const auto state=polygonState();
    return state.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
}
QJsonObject SessionRecovery::polygonState() const {
    const int current=oma_docs_current();
    if(current<0)return {};
    std::vector<double> xy(size_t(maximumPolygonPoints)*2);
    int tool=-1;
    const int count=oma_ts_polygon_get(xy.data(),maximumPolygonPoints,&tool);
    if(count<1 || tool<0)return {};
    QJsonArray points;
    for(int i=0;i<count;++i)points.append(QJsonArray{xy[size_t(i)*2],xy[size_t(i)*2+1]});
    return QJsonObject{{"version",1},{"tool",tool},{"points",points},
        {"native",QJsonObject{{"document",oma_docs_id(current)},
            {"revision",QString::number(oma_docs_revision(current))},{"stack",1}}}};
}
QJsonObject SessionRecovery::polygonUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current())return {};
    if(oma_ts_pending_kind()==OMA_TS_PENDING_DRAG)
        {error=tr("Finish the current canvas drag before copying the unfinished selection.");return {};}
    const auto state=polygonState();
    if(state.isEmpty())return {};
    if(!validPolygonState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The unfinished selection could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentPolygonRecord(QJsonObject record) const {
    if(record.contains("polygon") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       QString::fromUtf8(QJsonDocument(record["polygon"].toObject()).toJson(QJsonDocument::Compact))!=polygonToken()))record.remove("polygon");
    return record;
}
bool SessionRecovery::restorePolygon(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    if(!oma_ts_enabled()) {
        error=tr("The selection tools are unavailable in this session, so the unfinished selection could not be restored. The earlier session has been kept.");return false;
    }
    if(!m_transformTool || !m_transformTool(state["tool"].toInt())) {
        error=tr("The selection tool could not be selected, so the unfinished selection was not restored. The earlier session has been kept.");return false;
    }
    const auto points=state["points"].toArray();
    std::vector<double> xy;xy.reserve(size_t(points.size())*2);
    for(const auto &p:points) {xy.push_back(p.toArray()[0].toDouble());xy.push_back(p.toArray()[1].toDouble());}
    char why[512]={};
    if(const int code=oma_ts_polygon_restore(state["tool"].toInt(),xy.data(),points.size(),why,sizeof why)) {
        const QString detail=QString::fromUtf8(why);
        error=detail.isEmpty()
            ? tr("The unfinished selection could not be restored (step %1). The earlier session has been kept.").arg(code)
            : tr("The unfinished selection could not be restored: %1. The earlier session has been kept.").arg(detail);
        return false;
    }
    std::vector<double> back(size_t(maximumPolygonPoints)*2);int tool=-1;
    const int count=oma_ts_polygon_get(back.data(),maximumPolygonPoints,&tool);
    if(count!=points.size() || tool!=state["tool"].toInt()) {
        rollbackPolygon();
        error=tr("The restored selection does not match its document snapshot (wanted %1 vertices on tool %2; got %3 on tool %4; %5). The earlier session has been kept.")
            .arg(points.size()).arg(state["tool"].toInt()).arg(count).arg(tool).arg(QString::fromUtf8(why));
        return false;
    }
    for(int i=0;i<count;++i)
        if(std::abs(back[size_t(i)*2]-xy[size_t(i)*2])>0.5 || std::abs(back[size_t(i)*2+1]-xy[size_t(i)*2+1])>0.5) {
            rollbackPolygon();
            error=tr("The restored selection does not match its document snapshot (vertex %1). The earlier session has been kept.").arg(i);
            return false;
        }
    return true;
}
void SessionRecovery::rollbackPolygon() {
    if(oma_ts_enabled() && oma_ts_pending_kind()==OMA_TS_PENDING_POLYGON)
        oma_ts_key(1,OMA_TS_KEY_ESCAPE,0);
}
void SessionRecovery::rollbackCrop() {
    // Escape is how a user abandons a pending tool widget.
    if(oma_ts_enabled() && oma_ts_pending_kind()==OMA_TS_PENDING_CROP)
        oma_ts_key(1,OMA_TS_KEY_ESCAPE,0);
}
