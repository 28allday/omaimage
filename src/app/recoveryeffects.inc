namespace {
bool effectNumber(const QJsonValue &v,double low,double high) {
    return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble()>=low && v.toDouble()<=high;
}
bool validLayerPath(const QJsonValue &layer) {
    if(!layer.isArray() || layer.toArray().isEmpty() || layer.toArray().size()>128)return false;
    for(const auto &v:layer.toArray())if(!v.isDouble() || v.toDouble()!=v.toInt(-1) || v.toInt(-1)<0)return false;
    return true;
}
bool validNative(const QJsonObject &native,int document,const QString &revision) {
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    return native.keys()==QStringList{"document","revision"} && native["document"].isDouble() &&
        native["document"].toInt(-1)==document && native["revision"].toString()==revision && digits.match(revision).hasMatch();
}
// A filter capsule is the op, every introspected property, the blend and
// the dialog's one remembered control. Ops with a property the
// introspection cannot carry (curves, strings, objects) never produce one:
// a partial restore would silently lose the part that mattered.
bool validFilterState(const QJsonObject &state,int document,const QString &revision) {
    const auto props=state["props"].toObject(),ui=state["ui"].toObject();
    if(state["version"].toInt()!=1 || state.keys()!=QStringList{"blend","existing","layer","native","op","opacity","props","title","ui","version"} ||
       !validNative(state["native"].toObject(),document,revision) || !validLayerPath(state["layer"]) ||
       !state["op"].isString() || state["op"].toString().isEmpty() || state["op"].toString().size()>128 ||
       !state["title"].isString() || state["title"].toString().size()>256 ||
       !state["existing"].isDouble() || state["existing"].toDouble()!=state["existing"].toInt(-2) || state["existing"].toInt()<-1 || state["existing"].toInt()>=64 ||
       !effectNumber(state["opacity"],0,1) || !state["blend"].isDouble() || state["blend"].toDouble()!=state["blend"].toInt(-2) || state["blend"].toInt()<-1 || state["blend"].toInt()>256 ||
       props.size()>256 || ui.keys()!=QStringList{"smart"} || !ui["smart"].isBool())return false;
    for(auto it=props.begin();it!=props.end();++it) {
        if(it.key().isEmpty() || it.key().size()>64)return false;
        if(it.value().isArray()) {
            if(it.value().toArray().size()!=4)return false;
            for(const auto &c:it.value().toArray())if(!effectNumber(c,-1e6,1e6))return false;
        } else if(!effectNumber(it.value(),-1e12,1e12))return false;
    }
    return true;
}
bool validStyleState(const QJsonObject &state,int document,const QString &revision) {
    return state["version"].toInt()==1 && state.keys()==QStringList{"layer","native","page","version"} &&
        validNative(state["native"].toObject(),document,revision) && validLayerPath(state["layer"]) &&
        state["page"].isDouble() && state["page"].toDouble()==state["page"].toInt(-2) && state["page"].toInt()>=-1 && state["page"].toInt()<OMA_STYLE_COUNT;
}
QString compactToken(const QJsonObject &o) {
    return o.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}
int filterPropIndex(const QString &name) {
    for(int i=0;i<oma_filter_prop_count();++i) {
        const char *n,*l;int type,nc;double mn,mx,v;
        if(oma_filter_prop_info(i,&n,&l,&type,&mn,&mx,&v,&nc)==0 && QString::fromUtf8(n)==name)return i;
    }
    return -1;
}
}

QJsonObject SessionRecovery::effectUi() const {
    QVariant result;
    if(!m_window || !QMetaObject::invokeMethod(m_window,"effectUiState",Q_RETURN_ARG(QVariant,result)))return {};
    if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
    return QJsonObject::fromVariantMap(result.toMap());
}
QString SessionRecovery::filterToken() const { return compactToken(filterState()); }
QJsonObject SessionRecovery::filterState() const {
    const int current=oma_docs_current();
    if(current<0 || !oma_filter_active() || oma_fade_active())return {};
    int existingLayer=-1;const int existing=oma_filter_existing_index(&existingLayer);
    const int layerId=existing>=0 ? existingLayer : oma_layer_selected_id();
    int indexes[128];const int depth=oma_layer_index_path(layerId,indexes,128);
    if(depth<1)return {};
    QJsonArray layer;for(int i=0;i<depth;++i)layer.append(indexes[i]);
    QJsonObject props;
    for(int i=0;i<oma_filter_prop_count();++i) {
        const char *name,*label;int type,nc;double mn,mx,v;
        if(oma_filter_prop_info(i,&name,&label,&type,&mn,&mx,&v,&nc))return {};
        if(type<0)return {};   // not carried: no capsule rather than a partial one
        if(type==4) {
            double r=0,g=0,b=0,a=1;
            if(oma_filter_prop_get_color(i,&r,&g,&b,&a))return {};
            props[QString::fromUtf8(name)]=QJsonArray{r,g,b,a};
        } else props[QString::fromUtf8(name)]=v;
    }
    const auto ui=effectUi();
    return QJsonObject{{"version",1},{"op",QString::fromUtf8(oma_filter_op())},{"title",QString::fromUtf8(oma_filter_title())},
        {"layer",layer},{"existing",existing},{"props",props},{"opacity",oma_filter_get_opacity()},{"blend",oma_filter_get_blend_index()},
        {"ui",QJsonObject{{"smart",ui["smart"].toBool()}}},
        {"native",QJsonObject{{"document",oma_docs_id(current)},{"revision",QString::number(oma_docs_revision(current))}}}};
}
QJsonObject SessionRecovery::filterUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current() || !oma_filter_active())return {};
    // A Fade re-opens the undo stack, which does not survive a process.
    if(oma_fade_active())return {};
    const auto state=filterState();
    if(state.isEmpty())return {};
    if(!validFilterState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The open filter could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentFilterRecord(QJsonObject record) const {
    if(record.contains("filter") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       compactToken(record["filter"].toObject())!=filterToken()))record.remove("filter");
    return record;
}
bool SessionRecovery::restoreFilter(const QJsonObject &saved,QString &error) {
    if(saved.isEmpty())return true;
    // Builds predating the stable session identity recorded the GPU node
    // name when editing a saved effect. Retain its existing-effect index
    // and all values, normalizing only the operation's public identity.
    auto state=saved;
    state["op"]=QString::fromUtf8(oma_filter_canonical_op(saved["op"].toString().toUtf8().constData()));
    if(!m_effect.begin || !m_effect.edit || !m_effect.cancel) {
        error=tr("Filter dialogs are unavailable, so the open filter could not be restored. The earlier session has been kept.");return false;
    }
    const auto path=state["layer"].toArray();int indexes[128];
    for(int i=0;i<path.size() && i<128;++i)indexes[i]=path[i].toInt();
    const int layer=oma_layer_from_index_path(indexes,path.size());
    if(layer<0 || oma_layer_select(layer)) {
        error=tr("The layer the filter belonged to is no longer there. The earlier session has been kept.");return false;
    }
    const int existing=state["existing"].toInt();
    const bool opened=existing>=0 ? m_effect.edit(layer,existing) : m_effect.begin(state["op"].toString(),state["title"].toString());
    if(!opened || !oma_filter_active() || QString::fromUtf8(oma_filter_op())!=state["op"].toString()) {
        rollbackFilter();
        error=tr("The filter %1 could not be reopened. The earlier session has been kept.").arg(state["op"].toString());return false;
    }
    const auto props=state["props"].toObject();
    for(auto it=props.begin();it!=props.end();++it) {
        const int i=filterPropIndex(it.key());
        bool ok=i>=0;
        if(ok && it.value().isArray()) {
            const auto c=it.value().toArray();
            ok=oma_filter_prop_set_color(i,c[0].toDouble(),c[1].toDouble(),c[2].toDouble(),c[3].toDouble())==0;
        } else if(ok)ok=oma_filter_prop_set(i,it.value().toDouble())==0;
        if(!ok) {
            rollbackFilter();
            error=tr("The filter setting %1 could not be restored. The earlier session has been kept.").arg(it.key());return false;
        }
    }
    oma_filter_set_opacity(state["opacity"].toDouble());
    if(state["blend"].toInt()>=0)oma_filter_set_blend_index(state["blend"].toInt());
    QVariant result;
    if(m_window && !(QMetaObject::invokeMethod(m_window,"restoreEffectUi",Q_RETURN_ARG(QVariant,result),Q_ARG(QVariant,state["ui"].toObject().toVariantMap())) && result.toBool())) {
        rollbackFilter();error=tr("The filter dialog could not be restored. The earlier session has been kept.");return false;
    }
    // Prove the session holds what was captured: same op, effect, values
    // and blend. The title of an existing effect is the effect's own name.
    auto back=filterState();auto want=state;
    if(existing>=0) {back.remove("title");want.remove("title");}
    back.remove("native");want.remove("native");
    if(back!=want) {
        rollbackFilter();
        error=tr("The restored filter does not match its document snapshot. The earlier session has been kept.");return false;
    }
    return true;
}
void SessionRecovery::rollbackFilter() {
    if(oma_filter_active() && m_effect.cancel)m_effect.cancel();
}

QString SessionRecovery::styleToken() const { return compactToken(styleState()); }
QJsonObject SessionRecovery::styleState() const {
    const int current=oma_docs_current();
    if(current<0 || !oma_style_active())return {};
    int indexes[128];const int depth=oma_layer_index_path(oma_style_layer(),indexes,128);
    if(depth<1)return {};
    QJsonArray layer;for(int i=0;i<depth;++i)layer.append(indexes[i]);
    const auto ui=effectUi();
    const int page=ui.contains("page") ? ui["page"].toInt(-1) : -1;
    return QJsonObject{{"version",1},{"layer",layer},{"page",page>=0 && page<OMA_STYLE_COUNT ? page : -1},
        {"native",QJsonObject{{"document",oma_docs_id(current)},{"revision",QString::number(oma_docs_revision(current))}}}};
}
QJsonObject SessionRecovery::styleUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current() || !oma_style_active())return {};
    const auto state=styleState();
    if(state.isEmpty())return {};
    if(!validStyleState(state,oma_docs_id(index),QString::number(oma_docs_revision(index))))
        {error=tr("The open Layer Style dialog could not be copied.");return {};}
    return state;
}
QJsonObject SessionRecovery::currentStyleRecord(QJsonObject record) const {
    if(record.contains("style") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       compactToken(record["style"].toObject())!=styleToken()))record.remove("style");
    return record;
}
// The effects themselves are real layer effects and travel in the
// snapshot; what is reopened is the session and its dialog. The session's
// own Cancel cannot unwind edits made before the interruption.
bool SessionRecovery::restoreStyle(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    if(!m_effect.styleBegin || !m_effect.styleCancel) {
        error=tr("The Layer Style dialog is unavailable, so it could not be reopened. The earlier session has been kept.");return false;
    }
    const auto path=state["layer"].toArray();int indexes[128];
    for(int i=0;i<path.size() && i<128;++i)indexes[i]=path[i].toInt();
    const int layer=oma_layer_from_index_path(indexes,path.size());
    if(layer<0 || oma_layer_select(layer)) {
        error=tr("The layer the Layer Style dialog belonged to is no longer there. The earlier session has been kept.");return false;
    }
    // Showing a page enables its effect; only a page whose effect is on the
    // layer is asked for, the dialog picks the first enabled one otherwise.
    int page=state["page"].toInt(-1);
    if(page>=0 && oma_style_index(layer,page)<0)page=-1;
    if(!m_effect.styleBegin(page,layer) || !oma_style_active() || oma_style_layer()!=layer) {
        rollbackStyle();
        error=tr("The Layer Style dialog could not be reopened. The earlier session has been kept.");return false;
    }
    return true;
}
void SessionRecovery::rollbackStyle() {
    if(oma_style_active() && m_effect.styleCancel)m_effect.styleCancel();
}
