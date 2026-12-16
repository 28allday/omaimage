#include "textlibrary.h"
#include "../core/api/bridge.h"
#include <QFontDatabase>
#include <QRawFont>
#include <cmath>
#include <QSignalBlocker>
TextLibrary::TextLibrary(Typography &type,QObject *parent):QObject(parent),m_type(type),m_saved("text-styles.json",validPreset) {
    connect(&m_type,&Typography::changed,this,&TextLibrary::linkChanged);
}

namespace {
QList<int> linkedLayers(const QString &name) {
    QList<int> ids;
    std::function<void(int)> visit=[&](int id) {
        if(oma_text_is(id) && !name.compare(QString::fromUtf8(oma_text_style_link(id)),Qt::CaseInsensitive))ids.append(id);
        for(int i=0;i<oma_layer_child_count(id);++i)visit(oma_layer_child_at(id,i));
    };
    for(int i=0;i<oma_layer_top_count();++i)visit(oma_layer_top_at(i));
    return ids;
}
}

QString TextLibrary::linkedStyle() const {
    return QString::fromUtf8(oma_text_style_link(oma_layer_selected_id()));
}

bool TextLibrary::formatLinked(const QVariantMap &preset,const QList<int> &ids,const QVariantList *replacement) {
    if(oma_text_edit_current()>=0 || oma_filter_active() || oma_style_active())
        return fail(tr("Finish the current edit before updating linked text."));
    if(!validPreset(preset) || ids.isEmpty())return fail(tr("No linked text layers in this document."));
    for(int id:ids) {
        if(!oma_text_is(id))return fail(tr("Select an editable text layer."));
        if(oma_workspace_layer_locked(id,0))return fail(tr("Unlock “%1” before updating the style.").arg(QString::fromUtf8(oma_layer_name(id))));
    }
    if(oma_action_begin(ids.size()==1 && !replacement?"Link Text Style":"Update Linked Text"))return fail(tr("Finish the current edit first."));
    const auto layout=preset["layout"].toMap();
    const auto name=preset["name"].toString().toUtf8();
    bool ok=true;
    for(int id:ids) {
        ok=Typography::formatLayer(id,preset["characters"].toMap());
        if(ok && preset["paragraph"].toBool())
            ok=!oma_text_set_justify(id,layout["align"].toInt()) && !oma_text_set_line_spacing(id,layout["leading"].toDouble())
                && !oma_text_set_indent(id,layout["indent"].toDouble());
        if(ok)ok=!oma_text_set_style_link(id,name.constData());
        if(!ok)break;
    }
    // A failed library write must roll back every document edit. The
    // independent preset library, like Save, is outside document history.
    const bool writeFailed=ok && replacement && !m_saved.save(*replacement);
    oma_action_end(!ok || writeFailed);
    m_type.sync();
    if(!ok)return fail(tr("Could not format every linked layer. Check the text and installed fonts."));
    m_error.clear();
    if(!writeFailed)emit m_type.formatted();
    emit changed();
    return !writeFailed;
}

bool TextLibrary::link(int index) {
    if(index<0 || index>=m_saved.rows.size())return false;
    if(oma_layers_selected_count()!=1 || !m_type.available())return fail(tr("Select one editable text layer to link."));
    return formatLinked(m_saved.rows[index].toMap(),{oma_layer_selected_id()});
}
bool TextLibrary::updateLinked(int index) {
    if(index<0 || index>=m_saved.rows.size())return false;
    const auto preset=m_saved.rows[index].toMap();
    return formatLinked(preset,linkedLayers(preset["name"].toString()));
}
bool TextLibrary::unlink() {
    if(oma_layers_selected_count()!=1 || linkedStyle().isEmpty())return fail(tr("Select one linked text layer."));
    if(oma_text_edit_current()>=0 || oma_filter_active() || oma_style_active())return fail(tr("Finish the current edit before unlinking."));
    if(oma_text_set_style_link(oma_layer_selected_id(),""))return fail(tr("Unlock the text layer first."));
    m_error.clear();m_type.sync();emit changed();return true;
}

bool TextLibrary::validPreset(const QVariantMap &p) {
    if(!SavedPresets::validName(p["name"].toString()) || !Typography::validValues(p["characters"].toMap()) || p["paragraph"].metaType().id()!=QMetaType::Bool)return false;
    if(!p["paragraph"].toBool())return p.size()==3;
    const auto values=p["layout"].toMap();const double leading=values["leading"].toDouble(),indent=values["indent"].toDouble(),align=values["align"].toDouble();
    return p.size()==4 && values.size()==3 && std::isfinite(leading) && std::abs(leading)<=8192 && std::isfinite(indent) && std::abs(indent)<=8192 && align>=0 && align<=3 && align==int(align);
}
bool TextLibrary::save(const QString &value,bool paragraph,bool replace) {
    const auto name=value.trimmed();if(!SavedPresets::validName(name))return fail(tr("Use a name of 1–64 characters on one line."));
    if(!m_type.available())return fail(tr("Select a text layer first."));
    if(!m_type.style()["mixed"].toStringList().isEmpty())return fail(tr("Select characters with the same formatting before saving a style."));
    QVariantMap preset{{"name",name},{"paragraph",paragraph},{"characters",m_type.captureValues()}};
    if(paragraph){const int id=oma_layer_selected_id();preset["layout"]=QVariantMap{{"align",oma_text_get_justify(id)},{"leading",oma_text_get_line_spacing(id)},{"indent",oma_text_get_indent(id)}};}
    if(!validPreset(preset))return fail(tr("This formatting cannot be saved as a style."));
    auto rows=m_saved.rows;int existing=-1;for(int i=0;i<rows.size();++i)if(rows[i].toMap()["name"].toString().compare(name,Qt::CaseInsensitive)==0)existing=i;
    if(existing>=0 && !replace)return fail(tr("That name exists. Use Replace to update it."));
    if(existing>=0) {
        rows[existing]=preset;
        const auto ids=linkedLayers(name);
        if(!ids.isEmpty())return formatLinked(preset,ids,&rows);
    } else rows<<preset;
    m_error.clear();const bool ok=m_saved.save(rows);emit changed();return ok;
}
bool TextLibrary::apply(int index){return index>=0 && index<m_saved.rows.size() && applyPreset(m_saved.rows[index].toMap());}
bool TextLibrary::applyPreset(const QVariantMap &preset) {
    if(oma_filter_active() || oma_style_active())return fail(tr("Apply or cancel the current effect first."));
    if(!validPreset(preset) || !m_type.available())return fail(tr("Select an editable text layer to apply this style."));
    const int id=oma_layer_selected_id();const bool paragraph=preset["paragraph"].toBool();
    if(!paragraph) {
        // Let Typography record the actual selected character range. A caret
        // changes insertion style only and must not become a whole-layer action.
        const bool ok=m_type.applyValues(preset["characters"].toMap());
        if(!ok)return fail(tr("The style could not be applied. Its font may be unavailable."));
        m_error.clear();emit changed();return true;
    }
    QSignalBlocker blocked(m_type);
    const bool transaction=paragraph && oma_text_edit_current()<0;
    if(transaction && oma_text_edit_begin(id,0))return fail(tr("Finish the current edit first."));
    m_type.sync();
    // Paragraph presets apply to the entire text layer. Character presets
    // respect the current selection/insertion point through Typography.
    if(paragraph && oma_text_edit_current()>=0)m_type.select(int(QString::fromUtf8(oma_text_get(id)).size()),0,int(QString::fromUtf8(oma_text_get(id)).size()));
    bool ok=m_type.applyValues(preset["characters"].toMap());
    if(ok && paragraph){const auto p=preset["layout"].toMap();ok=!oma_text_set_justify(id,p["align"].toInt()) && !oma_text_set_line_spacing(id,p["leading"].toDouble()) && !oma_text_set_indent(id,p["indent"].toDouble());}
    if(transaction)oma_text_edit_end(!ok);
    blocked.unblock();m_type.sync();if(ok){m_error.clear();emit performed({{"op","text-style"},{"preset",preset}});emit m_type.formatted();emit changed();return true;}
    return fail(tr("The style could not be applied. Its font may be unavailable."));
}
bool TextLibrary::remove(int index) {
    if(index<0 || index>=m_saved.rows.size())return false;
    if(!linkedLayers(m_saved.rows[index].toMap()["name"].toString()).isEmpty())
        return fail(tr("Unlink this style from the current document before deleting it."));
    auto rows=m_saved.rows;rows.removeAt(index);m_error.clear();
    const bool ok=m_saved.save(rows);emit changed();return ok;
}
QVariantList TextLibrary::glyphs(const QString &name,int block,const QString &search) {
    static const uint ranges[][2]={{0x20,0x024f},{0x370,0x52f},{0x2000,0x206f},{0x20a0,0x20cf},{0x2190,0x22ff},{0x2300,0x27bf},{0xfb00,0xfb4f},{0x1f300,0x1faff}};
    if(block<0 || block>=int(sizeof(ranges)/sizeof(*ranges)))return {};
    const QString key=name+QString::number(block);if(key!=m_glyphKey) {
        const auto file=QString::fromUtf8(oma_font_lookup_field(qPrintable(name),4));
        const auto family=QString::fromUtf8(oma_font_lookup_field(qPrintable(name),2));
        const auto face=QString::fromUtf8(oma_font_lookup_field(qPrintable(name),3));
        if(file.isEmpty() || family.isEmpty())return {};
        QFontDatabase::addApplicationFont(file);QFont font(family);font.setStyleName(face);font.setPixelSize(28);font.setStyleStrategy(QFont::NoFontMerging);
        const auto raw=QRawFont::fromFont(font);m_glyphs.clear();if(!raw.isValid())return {};
        for(uint c=ranges[block][0];c<=ranges[block][1];++c)if(raw.supportsCharacter(c) && QChar::isPrint(c)) {
            const char32_t code=c;m_glyphs<<QVariantMap{{"text",QString::fromUcs4(&code,1)},{"code",QString("U+%1").arg(c,4,16,QChar('0')).toUpper()},{"family",family},{"face",face}};
        }m_glyphKey=key;
    }
    if(search.trimmed().isEmpty())return m_glyphs;
    QVariantList matches;for(const auto &v:m_glyphs){const auto g=v.toMap();if(g["code"].toString().contains(search.trimmed(),Qt::CaseInsensitive) || g["text"].toString().contains(search))matches<<v;}return matches;
}
