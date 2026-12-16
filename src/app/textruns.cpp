#include "textruns.h"
#include "../core/api/bridge.h"
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QStringList>
#include <QtMath>

static QString scaledSize(const TextRuns::Attributes &attributes,double fallback,double factor) {
    QString size=attributes.value("size");bool ok=false;
    const bool pixels=size.endsWith("px"),points=size.endsWith("pt");
    double n=pixels||points?size.chopped(2).toDouble(&ok):size.toDouble(&ok)/1024.;
    if(!ok)n=fallback;
    return QString::number(n*factor,'g',12)+(pixels?"px":"pt");
}
// A Pango font description lists its variations last, after the size.
static int variationsAt(const QString &font){return font.startsWith('@')?0:font.indexOf(" @");}
// Set (or with an empty value remove) one variation tag of a run font.
static QString withVariation(const QString &font,const QString &tag,const QString &value){
    const int at=variationsAt(font);
    QString head=at<0?font:font.left(at);QStringList items;
    if(at>=0)for(const auto &item:font.mid(at).trimmed().mid(1).split(',',Qt::SkipEmptyParts))
        if(!item.startsWith(tag+"="))items<<item;
    if(!value.isEmpty())items<<tag+"="+value;
    head=head.trimmed();
    if(items.isEmpty())return head;
    return head.isEmpty()?"@"+items.join(','):head+" @"+items.join(',');
}
bool TextRuns::boundary(const QString &text,int at) {
    return at>=0 && at<=text.size() && !(at>0 && at<text.size() && text[at-1].isHighSurrogate() && text[at].isLowSurrogate());
}
bool TextRuns::read(const QString &markup,const QString &plain,double defaultSize) {
    m_defaultSize=defaultSize;
    text.clear();runs.clear();empty.clear();error.clear();
    if(markup.isEmpty()){text=plain;if(!text.isEmpty())runs.append(Run{0,int(text.size()),{}});return true;}
    if(markup.size()>32*1024*1024){error="Text formatting is too large.";return false;}
    QXmlStreamReader reader(markup);
    QVector<Attributes> stack{Attributes{}};
    while(!reader.atEnd()) {
        auto token=reader.readNext();
        if(token==QXmlStreamReader::DTD || token==QXmlStreamReader::EntityReference) {error="Unsupported text markup entity.";return false;}
        if(token==QXmlStreamReader::StartElement) {
            if(stack.size()>128){error="Text formatting is nested too deeply.";return false;}
            Attributes attrs=stack.last();const QString tag=reader.name().toString();
            if(tag=="span") {
                Attributes local;
                for(const auto &attr:reader.attributes())local[attr.name().toString()]=attr.value().toString();
                // Canonicalize local attributes before merging with inherited
                // ones so aliases cannot accidentally override a child value.
                for(const auto &pair:QVector<QPair<QString,QString>>{{"face","font_family"},{"family","font_family"},{"font_desc","font"},{"font_size","size"},{"font_style","style"},{"font_weight","weight"},{"font_variant","variant"},{"font_stretch","stretch"},{"color","foreground"},{"fgcolor","foreground"},{"bgcolor","background"}})
                    if(local.contains(pair.first))local[pair.second]=local.take(pair.first);
                Attributes basis=attrs;
                if(local.contains("font")) {
                    double size=-1;int pixels=0;
                    const QString font=QString::fromUtf8(oma_text_font_without_size(local["font"].toUtf8().constData(),&size,&pixels));
                    if(font.isEmpty())local.remove("font");else local["font"]=font;
                    if(size>=0) {
                        basis["size"]=QString::number(size,'g',12)+(pixels?"px":"pt");
                        if(!local.contains("size"))local["size"]=basis["size"];
                    }
                }
                const QString size=local.value("size");bool relative=false;double factor=1;
                if(size.endsWith('%')){factor=size.chopped(1).toDouble(&relative)/100.;}
                else if(size=="smaller" || size=="larger"){relative=true;factor=size=="larger"?1.2:1./1.2;}
                if(relative)local["size"]=scaledSize(basis,defaultSize,factor);
                for(auto attr=local.begin();attr!=local.end();++attr) {
                    const QString key=attr.key();
                    if(attrs.contains(key) && (key=="baseline_shift" || key=="font_scale" || key=="font_features")) {
                        error="This nested character formatting is preserved but cannot be edited yet.";return false;
                    }
                    attrs[key]=attr.value();
                }
            }
            else if(tag=="b")attrs["weight"]="bold";
            else if(tag=="i")attrs["style"]="italic";
            else if(tag=="u")attrs["underline"]="single";
            else if(tag=="s" || tag=="strike")attrs["strikethrough"]="true";
            else if(tag=="tt")attrs["font_family"]="monospace";
            else if(tag=="big" || tag=="small")attrs["size"]=scaledSize(attrs,defaultSize,tag=="big"?1.2:1./1.2);
            else if(tag=="sub" || tag=="sup") {
                if(attrs.contains("baseline_shift")){error="Nested superscript/subscript is preserved but cannot be edited yet.";return false;}
                attrs["baseline_shift"]=tag=="sup"?"superscript":"subscript";
                attrs["font_scale"]=tag=="sup"?"superscript":"subscript";
            } else if(tag!="markup") {error="This text uses unsupported markup: "+tag;return false;}
            stack.append(attrs);empty=attrs;
        } else if(token==QXmlStreamReader::EndElement) {
            if(stack.size()<2){error="Unbalanced text markup.";return false;}stack.removeLast();
        } else if(token==QXmlStreamReader::Characters) {
            const QString part=reader.text().toString();const int start=text.size();text+=part;
            if(!part.isEmpty())runs.append({start,int(text.size()),stack.last()});
        }
    }
    if(reader.hasError() || text!=plain){error="The text and its formatting do not match.";return false;}
    compact();return true;
}
void TextRuns::compact() {
    QVector<Run> result;
    for(const auto &run:runs) {
        if(run.end<=run.start)continue;
        if(!result.isEmpty() && result.last().end==run.start && result.last().attributes==run.attributes)result.last().end=run.end;
        else result.append(run);
    }
    runs=std::move(result);
}
TextRuns::Attributes TextRuns::at(int position,bool preceding) const {
    if(runs.isEmpty())return empty;
    int pos=qBound(0,position-(preceding && position>0?1:0),int(text.size())-1);
    for(const auto &run:runs)if(pos>=run.start && pos<run.end)return run.attributes;
    return {};
}
void TextRuns::replace(int position,int removed,const QString &inserted,const Attributes &typing) {
    if(!boundary(text,position) || !boundary(text,position+removed))return;
    QVector<Run> result;const int end=position+removed,delta=inserted.size()-removed;
    for(auto run:runs)if(run.start<position){run.end=qMin(run.end,position);result.append(run);}
    if(!inserted.isEmpty())result.append({position,position+int(inserted.size()),typing});
    for(auto run:runs)if(run.end>end){run.start=qMax(run.start,end)+delta;run.end+=delta;result.append(run);}
    text.replace(position,removed,inserted);runs=std::move(result);empty=typing;compact();
}
void TextRuns::format(int start,int end,const Attributes &attributes,const QStringList &remove) {
    if(!boundary(text,start) || !boundary(text,end) || end<start)return;
    auto apply=[&](Attributes attrs) {
        // Tracking is proportional to the em. Pango stores it in pixel units,
        // so a size edit must rescale it before applying the new font size.
        if(attributes.contains("size") && attrs.contains("letter_spacing") &&
           !attributes.contains("letter_spacing") && !remove.contains("letter_spacing")) {
            double xr=72,yr=72;oma_image_get_resolution(&xr,&yr);if(yr<=0)yr=72;
            auto pixels=[&](QString value,double fallback) {
                bool ok=false;double size;
                if(value.endsWith("px"))size=value.chopped(2).toDouble(&ok);
                else if(value.endsWith("pt"))size=value.chopped(2).toDouble(&ok)*yr/72;
                else size=value.toDouble(&ok)*yr/(1024.*72);
                return ok?size:fallback;
            };
            const double oldSize=pixels(attrs.value("size"),m_defaultSize*yr/72.),newSize=pixels(attributes.value("size"),0);
            bool ok=false;const double spacing=attrs["letter_spacing"].toDouble(&ok)/1024.;
            if(ok && oldSize>0 && newSize>0 && std::isfinite(oldSize) && std::isfinite(newSize)) {
                double tracking=spacing/oldSize;
                const double encoded=std::round(tracking*1000.)/1000.;
                if(std::abs(encoded*oldSize-spacing)<=.5/1024.)tracking=encoded;
                attrs["letter_spacing"]=QString::number(qRound64(tracking*newSize*1024.));
            }
        }
        for(const auto &key:remove)attrs.remove(key);
        // Another font keeps the run's private reference controls (X tags),
        // not the previous family's axis values.
        const QString previous=attrs.value("font");
        for(auto i=attributes.begin();i!=attributes.end();++i)if(!i.key().startsWith('@'))attrs[i.key()]=i.value();
        if(attributes.contains("font") && variationsAt(attributes["font"])<0 && variationsAt(previous)>=0)
            for(const auto &item:previous.mid(variationsAt(previous)).trimmed().mid(1).split(',',Qt::SkipEmptyParts))
                if(item.startsWith('X') && item.indexOf('=')==4)attrs["font"]=withVariation(attrs["font"],item.left(4),item.mid(5));
        for(auto i=attributes.begin();i!=attributes.end();++i)if(i.key().startsWith('@'))
            attrs["font"]=withVariation(attrs.value("font"),i.key().mid(1),i.value());
        if(attrs.contains("font") && attrs["font"].isEmpty())attrs.remove("font");
        return attrs;
    };
    if(start==end){empty=apply(empty);return;}
    QVector<Run> result;
    for(const auto &run:runs) {
        if(run.end<=start || run.start>=end){result.append(run);continue;}
        if(run.start<start)result.append({run.start,start,run.attributes});
        auto attrs=apply(run.attributes);
        result.append({qMax(run.start,start),qMin(run.end,end),attrs});
        if(run.end>end)result.append({end,run.end,run.attributes});
    }
    runs=std::move(result);compact();
}
void TextRuns::clear(int start,int end) {
    QStringList keys;for(const auto &run:runs)for(auto i=run.attributes.begin();i!=run.attributes.end();++i)if(!keys.contains(i.key()))keys<<i.key();
    format(start,end,{},keys);
}
QString TextRuns::markup() const {
    QString result;QXmlStreamWriter writer(&result);writer.writeStartElement("markup");
    auto span=[&](Attributes attrs,const QString &part){
        // Pixel sizes are kept separately in the editor so choosing another
        // face cannot discard them. Pango stores them in a font description.
        if(attrs.value("size").endsWith("px")) {
            const QString size=attrs.take("size"),font=attrs.value("font");
            const int at=variationsAt(font);
            attrs["font"]=font.isEmpty()?size:at<0?font+" "+size:
                (font.left(at).trimmed().isEmpty()?size:font.left(at).trimmed()+" "+size)+" "+font.mid(at).trimmed();
        }
        if(!attrs.isEmpty()){writer.writeStartElement("span");for(auto i=attrs.begin();i!=attrs.end();++i)writer.writeAttribute(i.key(),i.value());}
        writer.writeCharacters(part);if(!attrs.isEmpty())writer.writeEndElement();
    };
    if(runs.isEmpty())span(empty,"");else for(const auto &run:runs)span(run.attributes,text.mid(run.start,run.end-run.start));
    writer.writeEndElement();return result;
}
