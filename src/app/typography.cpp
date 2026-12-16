#include "typography.h"
#include "../core/api/bridge.h"
#include "colourpipeline.h"
#include <QQuickTextDocument>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QTextBlockFormat>
#include <QFontDatabase>
#include <QSet>
#include <QScopedValueRollback>
#include <QRegularExpression>
#include <cmath>
#include <QJsonDocument>
#include <QJsonArray>

static QString nativeString(const char *value){return QString::fromUtf8(value?value:"");}
// A run font is "<alias> @tag=value,..." (TextRuns keeps sizes apart). The
// variations hold real font axes (variable fonts) and OmaImage's private
// reference controls: Xhsc/Xvsc character scale, Xkrn kerning mode and Xkrv
// manual pair value (thousandths of an em after the character).
static QString fontAlias(const QString &font){
    const int at=font.startsWith('@')?0:font.indexOf(" @");
    return (at<0?font:font.left(at)).trimmed();
}
static QMap<QString,double> fontVariations(const QString &font){
    QMap<QString,double> result;
    const int at=font.startsWith('@')?0:font.indexOf(" @");if(at<0)return result;
    for(const auto &item:font.mid(at).trimmed().mid(1).split(',',Qt::SkipEmptyParts)) {
        const auto pair=item.split('=');bool ok=false;
        const double value=pair.size()==2?pair[1].toDouble(&ok):0;
        if(ok && pair[0].size()==4 && std::isfinite(value))result[pair[0]]=value;
    }
    return result;
}
double Typography::resolution() const {double x=72,y=72;oma_image_get_resolution(&x,&y);return y>0?y:72;}
void Typography::attach(QObject *quick,QObject *editor) {
    auto *doc=qobject_cast<QQuickTextDocument*>(quick);if(!doc)return;
    if(m_document==doc->textDocument())return;
    if(m_document)disconnect(m_document,nullptr,this,nullptr);
    m_document=doc->textDocument();m_editor=editor;
    connect(m_document,&QTextDocument::contentsChange,this,&Typography::contentsChanged);
    sync();
}
QVariantMap Typography::base() const {
    const QString name=nativeString(oma_text_get_font(m_id));
    QString family=nativeString(oma_font_lookup_field(name.toUtf8().constData(),2));
    const QString face=nativeString(oma_font_lookup_field(name.toUtf8().constData(),3));
    double r=0,g=0,b=0,a=1;oma_text_get_color(m_id,&r,&g,&b,&a);
    return {{"font",name},{"family",family.isEmpty()?name:family},{"face",face},
        {"size",oma_text_get_size(m_id)},{"tracking",oma_text_get_letter_spacing(m_id)},
        {"color",QColor::fromRgbF(qBound(0.,r,1.),qBound(0.,g,1.),qBound(0.,b,1.),qBound(0.,a,1.))},
        {"features",QString()},{"language",QString()},{"noBreak",false},{"hyphenate",true},
        {"bold",face.contains("Bold",Qt::CaseInsensitive)},
        {"italic",face.contains("Italic",Qt::CaseInsensitive)||face.contains("Oblique",Qt::CaseInsensitive)},
        {"underline",false},{"strike",false},{"allCaps",false},{"smallCaps",false},{"script",0},{"baseline",0.},
        {"hscale",100.},{"vscale",100.},{"kerning",QStringLiteral("metrics")},{"kerningValue",0.},{"axes",QVariantMap()}};
}
QVariantMap Typography::resolved(const TextRuns::Attributes &attrs) const {
    auto result=base();
    const QString alias=fontAlias(attrs.value("font"));
    {
        const auto variations=fontVariations(attrs.value("font"));QVariantMap axes;
        for(auto i=variations.begin();i!=variations.end();++i) {
            if(i.key()=="Xhsc")result["hscale"]=i.value()*100;
            else if(i.key()=="Xvsc")result["vscale"]=i.value()*100;
            else if(i.key()=="Xkrn")result["kerning"]=i.value()==0?"none":i.value()==2?"optical":"metrics";
            else if(i.key()=="Xkrv")result["kerningValue"]=i.value();
            else if(!i.key().startsWith('X'))axes[i.key()]=i.value();
        }
        result["axes"]=axes;
    }
    if(!alias.isEmpty()) {
        const auto name=nativeString(oma_font_lookup_field(alias.toUtf8().constData(),0));
        const auto family=nativeString(oma_font_lookup_field(alias.toUtf8().constData(),2));
        const auto face=nativeString(oma_font_lookup_field(alias.toUtf8().constData(),3));
        result["font"]=name.isEmpty()?alias:name;result["family"]=family.isEmpty()?alias:family;result["face"]=face;
        result["bold"]=face.contains("Bold",Qt::CaseInsensitive);
        result["italic"]=face.contains("Italic",Qt::CaseInsensitive)||face.contains("Oblique",Qt::CaseInsensitive);
    }
    result["features"]=attrs.value("font_features");
    result["language"]=attrs.value("lang");
    result["noBreak"]=attrs.value("allow_breaks")=="false";
    result["hyphenate"]=attrs.value("insert_hyphens")!="false";
    if(attrs.contains("font_family"))result["family"]=attrs["font_family"];
    if(attrs.contains("size")) {
        const QString size=attrs["size"];bool ok=false;
        const bool pixels=size.endsWith("px");
        const double value=pixels||size.endsWith("pt")?size.chopped(2).toDouble(&ok):size.toDouble(&ok)/1024.;
        if(ok)result["size"]=pixels?value:value*resolution()/72.;
    }
    if(attrs.contains("letter_spacing"))result["tracking"]=attrs["letter_spacing"].toDouble()/1024.;
    if(attrs.contains("rise"))result["baseline"]=attrs["rise"].toDouble()/1024.;
    if(attrs.contains("weight"))result["bold"]=attrs["weight"]=="bold" || attrs["weight"]=="heavy" || attrs["weight"].toInt()>=600;
    if(attrs.contains("style"))result["italic"]=attrs["style"]!="normal";
    result["underline"]=attrs.contains("underline") && attrs["underline"]!="none";
    result["strike"]=attrs.value("strikethrough")=="true";
    result["allCaps"]=attrs.value("text_transform")=="uppercase";
    result["smallCaps"]=attrs.value("variant")=="small-caps";
    result["script"]=attrs.value("baseline_shift")=="superscript"?1:attrs.value("baseline_shift")=="subscript"?2:0;
    if(attrs.contains("foreground")) {
        QColor color(attrs["foreground"]);
        if(color.isValid()) {
            double r=color.redF(),g=color.greenF(),b=color.blueF();
            oma_text_run_color(m_id,1,&r,&g,&b);
            double alpha=1;const QString av=attrs.value("alpha");
            if(!av.isEmpty())alpha=av.endsWith('%')?av.chopped(1).toDouble()/100.:av.toDouble()/65535.;
            result["color"]=QColor::fromRgbF(qBound(0.,r,1.),qBound(0.,g,1.),qBound(0.,b,1.),qBound(0.,alpha,1.));
        }
    }
    return result;
}
QVariantMap Typography::style() const {
    if(!available())return base();
    auto value=resolved(m_typingSet?m_typing:m_runs.at(m_start,m_start==m_end));QStringList mixed;
    if(!m_active || m_start<m_end)for(const auto &run:m_runs.runs)if(!m_active || (run.end>m_start && run.start<m_end)) {
        const auto other=resolved(run.attributes);
        for(auto i=value.begin();i!=value.end();++i)if(other[i.key()]!=i.value() && !mixed.contains(i.key()))mixed<<i.key();
    }
    value["mixed"]=mixed;return value;
}
QVariantList Typography::fontAxes() const {
    if(!available())return {};
    const auto attrs=m_typingSet?m_typing:m_runs.at(m_start,m_start==m_end);
    QString alias=fontAlias(attrs.value("font"));
    if(alias.isEmpty())alias=nativeString(oma_font_lookup_field(oma_text_get_font(m_id),1));
    const auto json=QJsonDocument::fromJson(QByteArray(oma_font_axes(alias.toUtf8().constData())));
    return json.array().toVariantList();
}
QString Typography::scope() const {
    if(m_id<0)return tr("Defaults for new text");
    if(!m_active)return tr("Selected text layer");
    return m_start<m_end?tr("Selected characters"):tr("Insertion style");
}
QVariantMap Typography::shape() const {
    double bend=0;
    const int kind=oma_text_shape(m_id,&bend);
    return {{"kind",kind},{"bend",bend}};
}
bool Typography::setShape(int kind,double bend) {
    m_shapeError.clear();
    if(!available() || m_id!=oma_layer_selected_id() || oma_layers_selected_count()!=1 || oma_filter_active() || oma_style_active())
        m_shapeError=tr("Select one editable text layer and finish any effect first.");
    else if(oma_workspace_layer_locked(m_id,0) || oma_workspace_layer_locked(m_id,1))
        m_shapeError=tr("Unlock the text layer and its position first.");
    else if(oma_text_set_shape(m_id,kind,bend))
        m_shapeError=kind==2 ? tr("Use point text without a transform and select one continuous path in the Paths panel.")
                             : tr("This layout could not be drawn. The original text is unchanged.");
    if(!m_shapeError.isEmpty()){emit changed();return false;}
    sync();emit formatted();return true;
}
void Typography::sync() {loadLayer(oma_layer_selected_id());}
bool Typography::formatLayer(int id,const QVariantMap &values) {
    if(oma_text_edit_current()>=0 || !oma_text_is(id) || oma_workspace_layer_locked(id,0))return false;
    Typography formatter;
    formatter.loadLayer(id);
    return formatter.applyValues(values);
}
void Typography::loadLayer(int selected) {
    if(m_guard)return;
    const int id=oma_text_is(selected)?selected:-1;
    const bool active=id>=0 && oma_text_edit_current()==id;
    const QString plain=id>=0?nativeString(oma_text_get(id)):QString();
    const QString markup=id>=0?nativeString(oma_text_markup(id)):QString();
    const double defaultSize=oma_text_get_size(id)*72./resolution();
    const bool selectedAll=m_active && m_start==0 && m_end==m_runs.text.size() && m_start<m_end;
    const bool replaced=id!=m_id || active!=m_active || plain!=m_runs.text || markup!=m_markup || defaultSize!=m_runs.defaultSizePoints();
    if(m_id!=id)m_shapeError.clear();
    m_id=id;m_active=active;
    if(replaced) {
        m_typingSet=false;m_markup=markup;
        m_runs.read(markup,plain,defaultSize);m_error=m_runs.error;
        m_cursor=qBound(0,m_cursor,int(plain.size()));m_start=qBound(0,m_start,int(plain.size()));m_end=qBound(m_start,m_end,int(plain.size()));
    }
    if(m_document && m_active && m_document->toPlainText()!=plain) {
        QScopedValueRollback<bool> guard(m_guard,true);
        m_document->setPlainText(plain);
        if(selectedAll && m_editor) {
            m_start=0;m_end=m_cursor=plain.size();
            QMetaObject::invokeMethod(m_editor,"select",Q_ARG(int,0),Q_ARG(int,int(plain.size())));
        }
    }
    paint();emit changed();
}
void Typography::select(int cursor,int start,int end) {
    if(m_guard || !m_active)return;
    cursor=qBound(0,cursor,int(m_runs.text.size()));start=qBound(0,start,int(m_runs.text.size()));end=qBound(start,end,int(m_runs.text.size()));
    if(cursor==m_cursor && start==m_start && end==m_end)return;
    m_cursor=cursor;m_start=start;m_end=end;m_typingSet=false;emit changed();emit selectionChanged();
}
bool Typography::selectionFormatting() const {return available() && (rich() || (m_active && (m_start!=0 || m_end!=m_runs.text.size())));}
TextRuns::Attributes Typography::attributes(const QString &key,const QVariant &value) const {
    if(key=="font") {
        const QString alias=nativeString(oma_font_lookup_field(value.toString().toUtf8().constData(),1));
        if(!alias.isEmpty())return {{"font",alias}};
    }
    if(key=="size" && std::isfinite(value.toDouble()))return {{"size",QString::number(qRound64(qBound(1.,value.toDouble(),1000.)*72./resolution()*1024))}};
    if(key=="tracking" && std::isfinite(value.toDouble()))return {{"letter_spacing",QString::number(qRound64(qBound(-50.,value.toDouble(),200.)*1024))}};
    if(key=="baseline" && std::isfinite(value.toDouble()))return {{"rise",QString::number(qRound64(qBound(-500.,value.toDouble(),500.)*1024))}};
    if(key=="color") {
        const QColor color=value.value<QColor>();if(!color.isValid())return {};
        double r=color.redF(),g=color.greenF(),b=color.blueF();if(oma_text_run_color(m_id,0,&r,&g,&b))return {};
        auto hex=[](double n){return QString::number(qRound(qBound(0.,n,1.)*65535),16).rightJustified(4,'0');};
        return {{"foreground","#"+hex(r)+hex(g)+hex(b)},{"alpha",QString::number(qMax(1,qRound(color.alphaF()*65535)))}};
    }
    if(key=="features") {
        const QString features=value.toString();
        if(features.size()>512 || (!features.isEmpty() && !QRegularExpression("^[A-Za-z0-9]{4}=[0-9]{1,3}(,[A-Za-z0-9]{4}=[0-9]{1,3})*$").match(features).hasMatch()))return {};
        return {{"font_features",features}};
    }
    // Character scale and kerning mode: private variations, merged into each
    // run's own font by TextRuns ("@tag" keys; an empty value removes it).
    if((key=="hscale" || key=="vscale") && std::isfinite(value.toDouble())) {
        const double ratio=qBound(1.,value.toDouble(),1000.)/100.;
        return {{key=="hscale"?"@Xhsc":"@Xvsc",ratio==1?QString():QString::number(ratio,'g',6)}};
    }
    if(key=="kerning") {
        const QString mode=value.toString();
        // A mode chosen by name drops any manual pair value.
        if(mode=="metrics")return {{"@Xkrn",QString()},{"@Xkrv",QString()}};
        if(mode=="none")return {{"@Xkrn","0"},{"@Xkrv",QString()}};
        if(mode=="optical")return {{"@Xkrn","2"},{"@Xkrv",QString()}};
        return {};
    }
    // A manual pair value: the font's own kerning is off for the character,
    // as PSD has it; zero leaves it off with nothing added.
    if(key=="kerningValue" && std::isfinite(value.toDouble())) {
        const int units=qRound(qBound(-1000.,value.toDouble(),10000.));
        return {{"@Xkrn","0"},{"@Xkrv",units?QString::number(units):QString()}};
    }
    if(key=="axes") {
        TextRuns::Attributes result;const auto axes=value.toMap();
        for(auto i=axes.begin();i!=axes.end();++i) {
            bool ok=false;const double n=i.value().toDouble(&ok);
            if(!ok || !std::isfinite(n) || !QRegularExpression("^[a-z]{4}$|^[A-WYZ][A-Z0-9]{3}$").match(i.key()).hasMatch())return {};
            result["@"+i.key()]=QString::number(n,'g',8);
        }
        return result;
    }
    if(key=="language" && QRegularExpression("^([A-Za-z]{2,8}(-[A-Za-z0-9]{2,8})*)?$").match(value.toString()).hasMatch())return {{"lang",value.toString()}};
    if(key=="noBreak")return {{"allow_breaks",value.toBool()?"false":"true"}};
    if(key=="hyphenate")return {{"insert_hyphens",value.toBool()?"true":"false"}};
    if(key=="bold")return {{"weight",value.toBool()?"bold":"normal"}};
    if(key=="italic")return {{"style",value.toBool()?"italic":"normal"}};
    if(key=="underline")return {{"underline",value.toBool()?"single":"none"}};
    if(key=="strike")return {{"strikethrough",value.toBool()?"true":"false"}};
    if(key=="allCaps")return {{"text_transform",value.toBool()?"uppercase":"none"}};
    if(key=="smallCaps")return {{"variant",value.toBool()?"small-caps":"normal"}};
    if(key=="script")return {{"baseline_shift",value.toInt()==1?"superscript":value.toInt()==2?"subscript":"0"},{"font_scale",value.toInt()==1?"superscript":value.toInt()==2?"subscript":"none"}};
    return {};
}
bool Typography::write(const TextRuns &next) {
    const QString markup=next.markup();
    {QScopedValueRollback<bool> guard(m_guard,true);
        if(oma_text_set_markup(m_id,markup.toUtf8().constData())){m_error=tr("Could not apply this text formatting.");emit changed();return false;}
        m_runs=next;m_markup=markup;m_error.clear();paint();
    }
    emit changed();return true;
}
bool Typography::set(const QString &key,const QVariant &value) {
    return applyValues({{key,value}});
}
bool Typography::applyBasic(const QString &key,const QVariant &value) {
    sync();if(rich() && !available())return true;if(!selectionFormatting())return false;
    // Handled includes failure: never erase rich text by falling back to a
    // whole-layer/plain-string operation after a rejected edit.
    set(key,value);return true;
}
bool Typography::reset() {
    if(!available())return false;
    if(m_active && m_start==m_end){m_typing={};m_typingSet=true;emit changed();emit selectionChanged();return true;}
    auto next=m_runs;next.clear(m_active?m_start:0,m_active?m_end:int(next.text.size()));
    if(!write(next))return false;emit formatted();return true;
}
void Typography::contentsChanged(int position,int removed,int added) {
    if(m_guard || !m_document || !m_active || !available())return;
    const QString plain=m_document->toPlainText();
    if(plain==m_runs.text)return; // Char/block format changes carry no text edit.
    if(nativeString(oma_text_get(m_id))==plain){sync();return;}
    // Qt counts its terminal paragraph marker. Clamp only that marker.
    removed=qMin(removed,int(m_runs.text.size())-position);added=qMin(added,int(plain.size())-position);
    if(position<0 || removed<0 || added<0 || !TextRuns::boundary(m_runs.text,position) || !TextRuns::boundary(m_runs.text,position+removed))return;
    auto next=m_runs;
    auto typing=m_typingSet?m_typing:m_runs.at(position,removed==0);
    // A pair value belongs to its gap: typed characters do not take the one before them.
    if(typing.value("font").contains("Xkrv=")){auto insertion=m_runs;insertion.empty=typing;insertion.format(0,0,{{"@Xkrv",QString()}},{});typing=insertion.empty;}
    next.replace(position,removed,plain.mid(position,added),typing);
    if(next.text!=plain)return;
    const bool styled=rich() || !typing.isEmpty();
    if(styled) {if(!write(next))return;}
    else {QScopedValueRollback<bool> guard(m_guard,true);if(oma_text_set_string(m_id,plain.toUtf8().constData()))return;m_runs=next;}
    m_cursor=position+added;m_start=m_end=m_cursor;
    emit edited(plain);emit changed();
}
bool Typography::setText(const QString &plain) {
    sync();if(!available())return rich();
    if(plain==m_runs.text)return true;
    if(!rich())return false;
    // The single-line options field has no per-run document. Preserve every
    // unchanged prefix/suffix; the changed range inherits its first character.
    int first=0,oldEnd=m_runs.text.size(),newEnd=plain.size();
    while(first<oldEnd && first<newEnd && m_runs.text[first]==plain[first])++first;
    while(!TextRuns::boundary(m_runs.text,first))--first;
    while(oldEnd>first && newEnd>first && m_runs.text[oldEnd-1]==plain[newEnd-1]){--oldEnd;--newEnd;}
    while(!TextRuns::boundary(m_runs.text,oldEnd)){++oldEnd;++newEnd;}
    auto next=m_runs;next.replace(first,oldEnd-first,plain.mid(first,newEnd-first),m_runs.at(first,oldEnd==first));
    write(next);return true;
}
void Typography::paint() {
    if(!m_document || !m_active || m_document->toPlainText()!=m_runs.text || !m_error.isEmpty())return;
    QScopedValueRollback<bool> guard(m_guard,true);
    static QSet<QString> registered;
    QTextCursor cursor(m_document);cursor.beginEditBlock();
    for(const auto &run:m_runs.runs) {
        const auto values=resolved(run.attributes);const auto alias=run.attributes.value("font",base()["font"].toString());
        const auto file=nativeString(oma_font_lookup_field(alias.toUtf8().constData(),4));
        if(!file.isEmpty() && !registered.contains(file)){QFontDatabase::addApplicationFont(file);registered.insert(file);}
        QFont font(values["family"].toString());font.setStyleName(values["face"].toString());
        font.setPixelSize(qMax(1,qRound(values["size"].toDouble())));font.setBold(values["bold"].toBool());font.setItalic(values["italic"].toBool());
        if(run.attributes.contains("weight") || run.attributes.contains("style"))font.setStyleName({});
        font.setLetterSpacing(QFont::AbsoluteSpacing,values["tracking"].toDouble());
        for(const auto &setting:values["features"].toString().split(',',Qt::SkipEmptyParts)) {
            const auto bits=setting.split('=');if(bits.size()==2)if(auto tag=QFont::Tag::fromString(bits[0].toLatin1()))font.setFeature(*tag,bits[1].toUInt());
        }
        font.setCapitalization(values["allCaps"].toBool()?QFont::AllUppercase:values["smallCaps"].toBool()?QFont::SmallCaps:QFont::MixedCase);
        QTextCharFormat format;format.setFont(font);format.setFontUnderline(values["underline"].toBool());format.setFontStrikeOut(values["strike"].toBool());
        const int script=values["script"].toInt();format.setVerticalAlignment(script==1?QTextCharFormat::AlignSuperScript:script==2?QTextCharFormat::AlignSubScript:QTextCharFormat::AlignNormal);
        format.setBaselineOffset(values["baseline"].toDouble()/qMax(1.,values["size"].toDouble())*100.);
        QColor color=values["color"].value<QColor>();
        const bool native=rich() || oma_layer_is_clipped(m_id) || oma_layer_is_clipping_base(m_id);
        if(native)color=Qt::transparent;else if(auto *pipeline=ColourPipeline::instance())color=pipeline->swatch(color);
        format.setForeground(color);
        cursor.setPosition(run.start);cursor.setPosition(run.end,QTextCursor::KeepAnchor);cursor.setCharFormat(format);
    }
    cursor.endEditBlock();
}
void Typography::repaint(){paint();}
QVariantMap Typography::caret() const {
    if(!m_active)return {};
    /* a line: upright for horizontal type, across the column of vertical
     * type, across the path for type on a path */
    double line[4];
    if(oma_text_caret_line(m_id,m_runs.text.left(m_cursor).toUtf8().size(),line))return {};
    const double dx=line[2]-line[0],dy=line[3]-line[1];
    return {{"x",line[0]},{"y",line[1]},{"height",qMax(1.,std::hypot(dx,dy))},
            {"angle",std::atan2(-dx,dy)*180/M_PI}};
}
QVariantMap Typography::draft() const {
    QVariantMap result;if(m_typingSet)for(auto i=m_typing.begin();i!=m_typing.end();++i)result[i.key()]=i.value();
    return {{"set",m_typingSet},{"attributes",result}};
}
bool Typography::validTypingState(const QVariantMap &state) {
    if(state.keys()!=QStringList({"attributes","set"}) || state["set"].metaType().id()!=QMetaType::Bool || state["attributes"].metaType().id()!=QMetaType::QVariantMap)return false;
    const auto attrs=state["attributes"].toMap();if(attrs.size()>64 || (!state["set"].toBool() && !attrs.isEmpty()))return false;
    TextRuns test;for(auto i=attrs.begin();i!=attrs.end();++i) {
        if(i.value().metaType().id()!=QMetaType::QString || i.value().toString().size()>8192 || !QRegularExpression("^[a-z_]+$").match(i.key()).hasMatch())return false;
        test.empty[i.key()]=i.value().toString();
    }
    return oma_text_markup_valid(test.markup().toUtf8().constData())==0;
}
bool Typography::restoreDraft(const QVariantMap &state) {
    if(!validDraft(state))return false;m_typing.clear();const auto attrs=state["attributes"].toMap();
    for(auto i=attrs.begin();i!=attrs.end();++i)m_typing[i.key()]=i.value().toString();m_typingSet=state["set"].toBool();emit changed();return true;
}

QVariantMap Typography::captureValues() const {
    auto result=style();for(const auto &key:QStringList{"family","face","mixed"})result.remove(key);
    result["color"]=result["color"].value<QColor>().name(QColor::HexArgb);return result;
}
bool Typography::validValues(const QVariantMap &values) {
    const QSet<QString> bools={"bold","italic","underline","strike","allCaps","smallCaps","noBreak","hyphenate"};
    if(values.isEmpty() || values.size()>24)return false;
    for(auto i=values.begin();i!=values.end();++i) {
        const QString key=i.key();const QVariant v=i.value();
        if(bools.contains(key)){if(v.metaType().id()!=QMetaType::Bool)return false;continue;}
        if(key=="font"){if(v.toString().isEmpty() || v.toString().size()>512)return false;continue;}
        if(key=="color"){if(!QColor(v.toString()).isValid() && !v.value<QColor>().isValid())return false;continue;}
        if(key=="features"){if(v.toString().size()>512 || (!v.toString().isEmpty() && !QRegularExpression("^[A-Za-z0-9]{4}=[0-9]{1,3}(,[A-Za-z0-9]{4}=[0-9]{1,3})*$").match(v.toString()).hasMatch()))return false;continue;}
        if(key=="language"){if(!QRegularExpression("^([A-Za-z]{2,8}(-[A-Za-z0-9]{2,8})*)?$").match(v.toString()).hasMatch())return false;continue;}
        if(key=="kerning"){if(!QStringList{"metrics","optical","none"}.contains(v.toString()))return false;continue;}
        if(key=="kerningValue"){bool whole=false;const double k=v.toDouble(&whole);if(!whole || !std::isfinite(k) || k< -1000 || k>10000 || k!=std::floor(k))return false;continue;}
        if(key=="axes"){if(v.toMap().size()>16)return false;for(const auto &a:v.toMap()){bool ok=false;const double n=a.toDouble(&ok);if(!ok || !std::isfinite(n))return false;}continue;}
        bool ok=false;double n=v.toDouble(&ok);if(!ok || !std::isfinite(n))return false;
        if(key=="size"){if(n<1 || n>1000)return false;}
        else if(key=="tracking"){if(n< -50 || n>200)return false;}
        else if(key=="baseline"){if(n< -500 || n>500)return false;}
        else if(key=="script"){if(n<0 || n>2 || n!=int(n))return false;}
        else if(key=="hscale" || key=="vscale"){if(n<1 || n>1000)return false;}
        else return false;
    }return true;
}
bool Typography::applyValues(const QVariantMap &values) {
    if(!available() || !validValues(values))return false;
    TextRuns::Attributes attrs;QStringList remove;
    if(values.contains("font"))remove={"font_family","style","weight","stretch","variant"};
    for(auto i=values.begin();i!=values.end();++i){QVariant v=i.value();if(i.key()=="color" && v.metaType().id()!=QMetaType::QColor)v=QColor(v.toString());
        // Flattened runs need no font-scale span to restore ordinary text.
        if(i.key()=="script" && v.toInt()==0){remove<<"baseline_shift"<<"font_scale";continue;}
        // A static font captures an empty axis set; it changes nothing (a new
        // font already drops the previous family's axis values in TextRuns).
        if(i.key()=="axes" && v.toMap().isEmpty())continue;
        // A whole style names its kerning mode; a zero pair value beside it must not turn
        // that into manual kerning.
        if(i.key()=="kerningValue" && v.toDouble()==0 && values.contains("kerning"))continue;
        const auto next=attributes(i.key(),v);if(next.isEmpty())return false;
        for(auto a=next.begin();a!=next.end();++a)attrs[a.key()]=a.value();}
    // A pair value at the caret is for the gap there, which the character before it holds.
    const bool gap=m_active && m_start==m_end && m_cursor>0 && values.size()==1 && values.contains("kerningValue");
    int gapStart=m_cursor-1;
    while(gap && gapStart>0 && !TextRuns::boundary(m_runs.text,gapStart))--gapStart;
    if(m_active && m_start==m_end && !gap) {
        if(!m_typingSet)m_typing=m_runs.at(m_cursor,true);
        auto insertion=m_runs;insertion.empty=m_typing;insertion.format(0,0,attrs,remove);m_typing=insertion.empty;
        m_typingSet=true;emit changed();return true;
    }
    auto next=m_runs;next.format(gap?gapStart:m_active?m_start:0,gap?m_cursor:m_active?m_end:int(next.text.size()),attrs,remove);
    const int recordedStart=gap?gapStart:m_active?m_start:-1,recordedEnd=gap?m_cursor:m_active?m_end:-1;
    if(!write(next))return false;
    QVariantMap saved=values;if(saved.contains("color"))saved["color"]=QColor(saved["color"].toString()).isValid()?QColor(saved["color"].toString()).name(QColor::HexArgb):saved["color"].value<QColor>().name(QColor::HexArgb);
    emit performed({{"op","text-format"},{"values",saved},{"start",recordedStart},{"end",recordedEnd}});emit formatted();return true;
}
int Typography::feature(const QString &tag) const {
    if(style()["mixed"].toStringList().contains("features"))return -1;
    for(const auto &part:style()["features"].toString().split(','))if(part.startsWith(tag+"="))return part.mid(5).toInt();return -1;
}
bool Typography::setFeature(const QString &tag,int state) {
    if(!available() || !QRegularExpression("^[A-Za-z0-9]{4}$").match(tag).hasMatch() || state< -1 || state>1)return false;
    auto merge=[&](const QString &source){
        QMap<QString,QString> features;
        for(const auto &part:source.split(',',Qt::SkipEmptyParts)){const auto pair=part.split('=');if(pair.size()==2)features[pair[0]]=pair[1];}
        features.remove(tag);if(state>=0)features[tag]=QString::number(state);
        QStringList parts;for(auto i=features.begin();i!=features.end();++i)parts<<i.key()+"="+i.value();return parts.join(',');
    };
    if(m_active && m_start==m_end)return set("features",merge(style()["features"].toString()));
    auto next=m_runs;const int first=m_active?m_start:0,last=m_active?m_end:int(next.text.size());
    for(const auto &run:m_runs.runs)if(run.end>first && run.start<last)
        next.format(qMax(first,run.start),qMin(last,run.end),{{"font_features",merge(run.attributes.value("font_features"))}});
    if(next.runs.isEmpty())next.empty["font_features"]=merge(next.empty.value("font_features"));
    const int start=m_active?m_start:-1,end=m_active?m_end:-1;
    if(!write(next))return false;
    emit performed({{"op","text-feature"},{"tag",tag},{"state",state},{"start",start},{"end",end}});emit formatted();return true;
}

bool Typography::insert(const QString &text) {
    if(!available() || !m_active || !m_document || text.isEmpty() || text.size()>128)return false;
    const int start=m_start,end=m_end;QTextCursor cursor(m_document);cursor.setPosition(start);cursor.setPosition(end,QTextCursor::KeepAnchor);cursor.insertText(text);
    if(m_editor){m_editor->setProperty("cursorPosition",start+text.size());QMetaObject::invokeMethod(m_editor,"forceActiveFocus");}return true;
}
double Typography::indent() const{return oma_text_get_indent(m_id);}
bool Typography::setIndent(double pixels){if(!available() || oma_text_set_indent(m_id,pixels))return false;emit formatted();emit changed();return true;}
