#include "actions.h"
#include "../core/api/bridge.h"
#include <QScopedValueRollback>
#include <cmath>
Actions::Actions(EditingWorkspace &w,Typography &t,TextLibrary &l,QObject *parent):QObject(parent),m_workspace(w),m_type(t),m_library(l),m_saved("actions.json",validPreset) {
    connect(&w,&EditingWorkspace::performed,this,&Actions::record);
    connect(&t,&Typography::performed,this,&Actions::record);
    connect(&l,&TextLibrary::performed,this,&Actions::record);
}
bool Actions::validCommand(const QVariantMap &c) {
    if(EditingWorkspace::validCommand(c))return true;
    const QString op=c["op"].toString();
    auto integer=[&](const char *name,int low,int high) {
        bool ok=false;const double n=c.value(name).toDouble(&ok);
        return ok && n>=low && n<=high && n==std::floor(n);
    };
    if(op=="rotate")return c.size()==2 && integer("turns",1,3);
    if(op=="scale") {
        bool ok=false;const double dpi=c.value("resolution").toDouble(&ok);
        return c.size()==5 && integer("width",1,100000) && integer("height",1,100000) &&
            c["width"].toLongLong()*c["height"].toLongLong()<=268435456 && integer("method",0,4) &&
            ok && (dpi==0 || (dpi>=1 && dpi<=9600));
    }
    if(op=="text-feature") {const double start=c["start"].toDouble(),end=c["end"].toDouble(),state=c["state"].toDouble();return c.size()==5 && QRegularExpression("^[A-Za-z0-9]{4}$").match(c["tag"].toString()).hasMatch() && state>=-1&&state<=1&&state==int(state) && start>=-1&&end>=start&&end<=16*1024*1024&&start==int(start)&&end==int(end)&&((start==-1)==(end==-1));}
    if(op=="text-format") {const double start=c["start"].toDouble(),end=c["end"].toDouble();return c.size()==4 && Typography::validValues(c["values"].toMap()) && start>=-1 && end>=start && end<=16*1024*1024 && start==int(start) && end==int(end) && ((start==-1)==(end==-1));}
    if(op=="text-style")return c.size()==2 && TextLibrary::validPreset(c["preset"].toMap());
    if(op!="effect" || c.size()!=8)return false;
    // Only parameter-based effects can be replayed completely. Curves, Levels,
    // paint strokes, selections and external file operations are excluded.
    // The engine reports an adjustment layer by the original operation (Exposure, Brightness/
    // Contrast, Vibrance), which replays the same way: values by parameter name.
    static const QSet<QString> supported={"gegl:brightness-contrast","gimp:brightness-contrast","gegl:exposure","gegl:gaussian-blur","gegl:unsharp-mask","gegl:saturation",
        "oma:ps-exposure","oma:ps-brightness-contrast","oma:vibrance","oma:ps-photo-filter",
        "oma:light","oma:clarity-dehaze","oma:grain"};
    const auto target=c["target"].toString();
    if(!supported.contains(c["operation"].toString()) || c["title"].toString().size()>128 ||
       c["values"].toMap().size()>64 || c["colours"].toMap().size()>16 ||
       (target!="layer" && target!="adjustment" && target!="pixels"))return false;
    const double opacity=c["opacity"].toDouble(),blend=c["blend"].toDouble();if(!std::isfinite(opacity)||opacity<0||opacity>1||blend< -1||blend>=oma_blend_mode_count()||blend!=int(blend))return false;
    for(const auto &v:c["values"].toMap()){bool ok=false;double n=v.toDouble(&ok);if(!ok||!std::isfinite(n))return false;}
    for(const auto &v:c["colours"].toMap())if(!QColor(v.toString()).isValid())return false;
    return true;
}
bool Actions::validPreset(const QVariantMap &p){if(p.size()!=2 || !SavedPresets::validName(p["name"].toString()))return false;auto steps=p["steps"].toList();if(steps.isEmpty()||steps.size()>256)return false;for(const auto &v:steps)if(!validCommand(v.toMap()))return false;return true;}
bool Actions::start(){if(m_running || !oma_workspace_ready())return fail(tr("Finish the current edit before recording."));m_steps.clear();m_error.clear();m_document=oma_docs_id(oma_docs_current());m_layer=oma_layer_selected_id();m_history=oma_history_undo_count();m_historyToken=oma_history_token();m_pendingText.clear();m_recording=true;emit changed();return true;}
void Actions::record(const QVariantMap &command){
    if(!m_recording || m_running)return;
    m_document=oma_docs_id(oma_docs_current());m_layer=oma_layer_selected_id();m_history=oma_history_undo_count();m_historyToken=oma_history_token();
    m_pendingText=oma_text_edit_current()>=0?QString::fromUtf8(oma_text_get(m_layer)):QString();
    if(!validCommand(command)){m_recording=false;fail(tr("Recording stopped: that operation is not supported. Review the recorded steps before saving."));return;}
    if(m_steps.size()>=256){m_recording=false;fail(tr("Recording stopped at 256 steps."));return;}
    // Scrubbing the same property replaces the prior value; replay does not
    // need hundreds of intermediate positions or opacity values.
    if(!m_steps.isEmpty() && command["op"]=="property" && m_steps.last().toMap()["op"]=="property" && m_steps.last().toMap()["key"]==command["key"])m_steps.last()=command;
    else m_steps<<command;emit changed();
}
bool Actions::save(const QString &value,bool replace){
    if(m_recording || m_running)return fail(tr("Stop recording before saving."));
    QVariantMap preset{{"name",value.trimmed()},{"steps",m_steps}};if(!validPreset(preset))return fail(tr("Record at least one supported step and use a name of 1–64 characters."));
    auto rows=m_saved.rows;int existing=-1;for(int i=0;i<rows.size();++i)if(rows[i].toMap()["name"].toString().compare(value.trimmed(),Qt::CaseInsensitive)==0)existing=i;
    if(existing>=0 && !replace)return fail(tr("That name exists. Use Replace to update it."));
    if(existing>=0)rows[existing]=preset;else rows<<preset;m_error.clear();bool ok=m_saved.save(rows);emit changed();return ok;
}
bool Actions::remove(int i){if(m_running || m_recording || i<0 || i>=m_saved.rows.size())return false;auto rows=m_saved.rows;rows.removeAt(i);bool ok=m_saved.save(rows);emit changed();return ok;}
bool Actions::removeStep(int i){if(m_running || m_recording || i<0 || i>=m_steps.size())return false;m_steps.removeAt(i);emit changed();return true;}
QString Actions::describe(const QVariantMap &c) const {
    const QString op=c["op"].toString();if(op=="property")return tr("Set %1: %2").arg(c["key"].toString(),c["value"].toString());
    if(op=="text-feature")return tr("Set OpenType %1").arg(c["tag"].toString());
    if(op=="rotate")return tr("Rotate %1° clockwise").arg(90*c["turns"].toInt());
    if(op=="scale")return tr("Resize to %1 × %2 pixels").arg(c["width"].toInt()).arg(c["height"].toInt());
    if(op=="text-format")return tr("Format text: %1").arg(c["values"].toMap().keys().join(", "));
    if(op=="text-style")return tr("Apply text style: %1").arg(c["preset"].toMap()["name"].toString());
    if(op=="effect")return (c["target"]=="pixels" ? tr("Apply to pixels · %1") : tr("Add editable effect · %1")).arg(c["title"].toString());
    if(op=="duplicate")return tr("Duplicate selected layer");if(op=="auto-contrast")return tr("Auto contrast");
    return op=="flip-horizontal"?tr("Flip image horizontally"):tr("Flip image vertically");
}
bool Actions::execute(const QVariantMap &c){
    if(!validCommand(c))return false;const QString op=c["op"].toString();
    if(op=="rotate")return !oma_image_rotate(c["turns"].toInt());
    if(op=="scale")return !oma_image_scale(c["width"].toInt(),c["height"].toInt(),c["method"].toInt(),c["resolution"].toDouble());
    if(op=="text-style"){m_type.sync();return m_library.applyPreset(c["preset"].toMap());}
    if(op=="text-format" || op=="text-feature"){
        auto apply=[&]{return op=="text-feature"?m_type.setFeature(c["tag"].toString(),c["state"].toInt()):m_type.applyValues(c["values"].toMap());};
        m_type.sync();if(!m_type.available())return false;const int id=oma_layer_selected_id(),start=c["start"].toInt(),end=c["end"].toInt();
        if(start<0)return apply();
        const QString text=QString::fromUtf8(oma_text_get(id));if(end>text.size()||!TextRuns::boundary(text,start)||!TextRuns::boundary(text,end)||oma_text_edit_begin(id,0))return false;
        m_type.sync();m_type.select(end,start,end);const bool ok=apply();oma_text_edit_end(!ok);m_type.sync();return ok;
    }
    if(op!="effect")return m_workspace.execute(c);
    if(!oma_workspace_ready() || oma_layers_selected_count()!=1 || oma_workspace_layer_locked(oma_layer_selected_id(),0))return false;
    const bool pixels=c["target"]=="pixels";
    const int selected=oma_layer_selected_id();
    if(pixels && (oma_layer_is_smart(selected) || oma_text_is(selected) || oma_layer_is_vector(selected)))return false;
    int rc;if(c["target"]=="adjustment"){const int id=oma_adjustment_layer_new(qPrintable(c["operation"].toString()),qPrintable(c["title"].toString()));rc=id<0?1:oma_layer_filter_edit(id,0);}
    else rc=oma_filter_begin(qPrintable(c["operation"].toString()),qPrintable(c["title"].toString()));
    if(rc)return false;bool ok=true;auto values=c["values"].toMap(),colours=c["colours"].toMap();
    for(int i=0;i<oma_filter_prop_count();++i){const char *name,*label;int type,nc;double low,high,v;
        if(oma_filter_prop_info(i,&name,&label,&type,&low,&high,&v,&nc))continue;
        const QString key=QString::fromUtf8(name);if(values.contains(key)){double n=values.take(key).toDouble();if(n<low||n>high||oma_filter_prop_set(i,n))ok=false;}
        if(colours.contains(key)){QColor color(colours.take(key).toString());if(oma_filter_prop_set_color(i,color.redF(),color.greenF(),color.blueF(),color.alphaF()))ok=false;}}
    ok=ok&&values.isEmpty()&&colours.isEmpty();
    if(ok)ok=!oma_filter_set_opacity(c["opacity"].toDouble()) && (c["blend"].toInt()<0 || !oma_filter_set_blend_index(c["blend"].toInt()));
    if(ok)ok=!oma_filter_commit_mode(!pixels);
    if(!ok && oma_filter_active())oma_filter_cancel();
    return ok;
}
bool Actions::play(int index,bool allOpen){
    if(index<0 || index>=m_saved.rows.size())return false;
    return playPreset(m_saved.rows[index].toMap(),allOpen);
}
bool Actions::playPreset(const QVariantMap &preset,bool allOpen){
    if(m_recording || m_running || !oma_action_ready())return fail(tr("Stop recording and finish the current edit before playback."));
    if(!validPreset(preset))return fail(tr("This action is invalid."));
    QScopedValueRollback<bool> run(m_running,true);emit changed();const int original=oma_docs_current(),count=allOpen?oma_docs_count():1;int completed=0;
    bool ok=true;for(int d=0;d<count;++d){if(allOpen && oma_docs_select(d)){ok=false;break;}
        if(!oma_action_ready() || oma_action_begin(qPrintable(preset["name"].toString()))){ok=false;break;}
        for(const auto &v:preset["steps"].toList())if(!execute(v.toMap())){ok=false;break;}
        if(oma_action_end(!ok))ok=false;if(!ok)break;++completed;}
    if(allOpen)oma_docs_select(original);m_type.sync();m_running=false;emit edited();emit changed();
    if(!ok)return fail(tr("Action stopped after %1 document(s). Changes in the failed document were undone; completed documents remain editable.").arg(completed));
    m_error.clear();emit changed();return true;
}

void Actions::observe(){
    if(!m_recording || m_running || oma_filter_active() || oma_text_edit_current()>=0)return;
    const int doc=oma_docs_id(oma_docs_current()),layer=oma_layer_selected_id(),history=oma_history_undo_count();
    if(doc==m_document && layer==m_layer && oma_history_token()==m_historyToken)return;
    if(doc==m_document && layer==m_layer && oma_history_token()!=m_historyToken && !m_pendingText.isNull() && m_pendingText==QString::fromUtf8(oma_text_get(layer))){m_history=history;m_historyToken=oma_history_token();m_pendingText=QString();return;}
    m_recording=false;fail(tr("Recording stopped because the document, selection or an unsupported edit changed. Review the recorded steps before saving."));
}
