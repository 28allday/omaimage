#include "editingworkspace.h"
#include "../core/photowarp.h"
#include <algorithm>
#include <QBuffer>
#include <QImage>
#include "../core/api/bridge.h"
#include <QColor>
#include <QSet>
#include <QStringList>
#include <cmath>
static QString wsString(const char *s){return QString::fromUtf8(s?s:"");}
QVariantMap EditingWorkspace::selection() const {
    const int id=oma_layer_selected_id();int x=0,y=0,w=0,h=0;
    // Of the layer's paint, as the reference editor’s Properties panel shows a layer.
    if(oma_layer_paint_bounds(id,&x,&y,&w,&h)){oma_layer_get_offset(id,&x,&y);oma_layer_get_size(id,&w,&h);}
    OmaArtboardInfo board{};
    const bool artboard=id>=0 && oma_artboard_get(id,&board)==0;
    if(artboard){x=board.x;y=board.y;w=board.width;h=board.height;}
    const bool text=oma_text_is(id),smart=oma_layer_is_smart(id),adjustment=oma_layer_is_adjustment(id),shape=oma_layer_is_vector(id),group=oma_layer_is_group(id);
    QVariantList effects;
    for(int i=0;i<oma_layer_filter_count(id);++i)effects<<QVariantMap{{"index",i},{"name",wsString(oma_layer_filter_name(id,i))}};
    return {{"document",oma_docs_id(oma_docs_current())},{"id",id},{"count",oma_layers_selected_count()},
        {"name",wsString(oma_layer_name(id))},{"kind",id<0?tr("Document"):artboard?tr("Artboard"):text?tr("Text"):smart?tr("Smart Object"):adjustment?tr("Adjustment"):shape?tr("Shape"):group?tr("Group"):tr("Pixel layer")},
        {"text",text},{"smart",smart},{"adjustment",adjustment},{"shape",shape},{"group",group},{"artboard",artboard},
        {"artboardBackground",board.background},{"artboardRed",board.red*255},{"artboardGreen",board.green*255},{"artboardBlue",board.blue*255},
        {"x",x},{"y",y},{"width",w},{"height",h},{"opacity",oma_layer_get_opacity(id)},{"fill",oma_layer_get_fill(id)},
        {"positionLocked",bool(oma_workspace_layer_locked(id,1))},{"contentLocked",bool(oma_workspace_layer_locked(id,0))},
        {"hasMask",bool(oma_layer_has_mask(id))},{"maskEdit",bool(oma_layer_mask_get_edit(id))},{"maskEnabled",bool(oma_layer_mask_get_apply(id))},{"maskShow",bool(oma_layer_mask_get_show(id))},
        {"link",wsString(oma_smart_link_path(id))},{"effects",effects}};
}
QVariantMap EditingWorkspace::deformPhoto(const QVariantMap &request) {
    using namespace oma::core::photography;
    const auto problem = [](const QString &why) {return QVariantMap{{"ok",false},{"error",why}};};
    const int doc=request.value("document",-1).toInt(),layer=request.value("layer",-1).toInt();
    const int mode=request.value("mode",-1).toInt();
    if(mode<0 || mode>3)return problem(tr("Choose a transformation."));
    int x=0,y=0,width=0,height=0;
    if(oma_layer_render_bounds(layer,&x,&y,&width,&height))return problem(tr("Select a photograph layer."));
    Deformation op;
    op.kind=Deformation::Kind(mode);
    op.width=request.value("width",width).toInt();
    op.height=request.value("height",height).toInt();
    const auto pins=request["pins"].toList();
    if(pins.size()>32)return problem(tr("Use up to 32 pins."));
    for(const auto &v:pins) {
        const auto row=v.toList();
        if(row.size()!=4)return problem(tr("Invalid pin."));
        Pin pin{};
        for(int i=0;i<4;++i) {
            bool ok=false;
            pin[i]=row[i].toDouble(&ok);
            if(!ok || !std::isfinite(pin[i]))return problem(tr("Invalid pin position."));
        }
        op.pins.push_back(pin);
    }
    const bool apply=request["apply"].toBool();
    Photo preview;
    std::string error;
    if(!editPhotograph(doc,layer,op,apply?nullptr:&preview,error))return problem(QString::fromStdString(error));
    if(apply){emit edited();emit changed();return {{"ok",true}};}
    // Preview only. Full-resolution output stays in linear float until it
    // enters the document's own colour encoding in the bridge.
    QImage image(preview.w,preview.h,QImage::Format_RGBA8888);
    if(image.isNull())return problem(tr("Unable to create the preview."));
    const auto encode=[](float linear){
        const float t=std::clamp(linear,0.f,1.f);
        return qRound(255.f*(t<=.0031308f ? t*12.92f : 1.055f*std::pow(t,1.f/2.4f)-.055f));
    };
    for(int row=0;row<preview.h;++row) {
        auto *p=image.scanLine(row);
        const float *src=preview.pixels.data()+std::size_t(row)*preview.w*4;
        for(int column=0;column<preview.w;++column,src+=4,p+=4) {
            for(int c=0;c<3;++c)p[c]=encode(src[c]);
            p[3]=qRound(255.f*std::clamp(src[3],0.f,1.f));
        }
    }
    QBuffer png;
    if(!png.open(QIODevice::WriteOnly) || !image.save(&png,"PNG"))return problem(tr("Unable to encode the preview."));
    return {{"ok",true},{"width",width},{"height",height},
            {"url",QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.data().toBase64())}};
}
bool EditingWorkspace::photoStack(int mode) {
    m_error.clear();
    const int status = oma_photo_stack(mode);
    if (status == 0) emit edited();
    emit changed();
    return status == 0;
}
bool EditingWorkspace::validCommand(const QVariantMap &c) {
    const QString op=c.value("op").toString();
    if(op=="duplicate" || op=="auto-contrast" || op=="flip-horizontal" || op=="flip-vertical")return c.size()==1;
    if(op!="property" || c.size()!=3)return false;
    const QString key=c.value("key").toString();const QVariant value=c.value("value");
    if(key=="name")return !value.toString().trimmed().isEmpty() && value.toString().size()<=255 && !value.toString().contains('\n');
    if(QSet<QString>{"maskEnabled","maskShow","maskEdit"}.contains(key))return value.metaType().id()==QMetaType::Bool;
    bool ok=false;const double n=value.toDouble(&ok);if(!ok || !std::isfinite(n))return false;
    if(key=="x" || key=="y")return std::abs(n)<=100000 && n==std::round(n);
    if(key=="width" || key=="height")return n>=1 && n<=32768 && n==std::round(n);
    if(key=="opacity" || key=="fill")return n>=0 && n<=1;
    if(key=="artboardBackground")return n>=1 && n<=4 && n==std::round(n);
    if(key=="artboardRed" || key=="artboardGreen" || key=="artboardBlue")return n>=0 && n<=255;
    if(key=="blend")return n>=0 && n<oma_blend_mode_count() && n==std::round(n);
    return false;
}
bool EditingWorkspace::set(int doc,int layer,const QString &key,const QVariant &value) {
    if(doc!=oma_docs_id(oma_docs_current()) || layer!=oma_layer_selected_id())return fail(tr("The selection changed. Enter the value again for the current layer."));
    return execute({{"op","property"},{"key",key},{"value",value}});
}
bool EditingWorkspace::createArtboard(int document,const QVariantMap &settings) {
    if(document!=oma_docs_id(oma_docs_current()))return fail(tr("The document changed. Open New Artboard again for the current document."));
    if(!oma_workspace_ready())return fail(tr("Apply or cancel the current edit first."));
    const QStringList keys={"name","x","y","width","height","artboardBackground","artboardRed","artboardGreen","artboardBlue"};
    if(settings.size()!=keys.size())return fail(tr("Enter a name, dimensions and background for the artboard."));
    for(const auto &key:keys)if(!settings.contains(key) || !validCommand({{"op","property"},{"key",key},{"value",settings[key]}}))
        return fail(tr("Enter valid artboard dimensions and colour values."));
    const OmaArtboardInfo board{settings["x"].toInt(),settings["y"].toInt(),settings["width"].toInt(),settings["height"].toInt(),
        settings["artboardBackground"].toInt(),settings["artboardRed"].toDouble()/255,
        settings["artboardGreen"].toDouble()/255,settings["artboardBlue"].toDouble()/255};
    if(oma_artboard_create(qPrintable(settings["name"].toString().trimmed()),&board)<0)
        return fail(tr("The artboard could not be created. Check the dimensions, selected layers and their locks."));
    m_error.clear();emit edited();emit changed();return true;
}
bool EditingWorkspace::perform(const QString &operation){return execute({{"op",operation}});}
bool EditingWorkspace::execute(const QVariantMap &c) {
    if(!validCommand(c))return fail(tr("This action contains an unsupported value."));
    if(!oma_workspace_ready())return fail(tr("Apply or cancel the current edit first."));
    const int id=oma_layer_selected_id();const QString op=c["op"].toString();int result=1;
    if(op.startsWith("flip-"))result=oma_image_flip(op=="flip-vertical");
    else if(id<0 || oma_layers_selected_count()!=1)return fail(tr("Select one layer for this operation."));
    else if(op=="duplicate")result=oma_layer_duplicate(id)<0?1:0;
    else if(op=="auto-contrast")result=oma_workspace_layer_locked(id,0)?1:oma_auto_contrast();
    else {
        const QString key=c["key"].toString();const QVariant v=c["value"];
        if(key=="name")result=oma_layer_rename(id,qPrintable(v.toString().trimmed()));
        else if(key=="opacity"){oma_layer_set_opacity(id,v.toDouble());result=0;}
        else if(key=="fill")result=oma_layer_set_fill(id,v.toDouble());
        else if(key=="blend")result=oma_layer_set_blend_index(id,v.toInt());
        else if(key=="maskEnabled")result=oma_layer_mask_set_apply(id,v.toBool());
        else if(key=="maskShow")result=oma_layer_mask_set_show(id,v.toBool());
        else if(key=="maskEdit")result=oma_layer_mask_set_edit(id,v.toBool());
        else if(key=="artboardBackground" || key=="artboardRed" || key=="artboardGreen" || key=="artboardBlue") {
            OmaArtboardInfo board{};
            if(!oma_artboard_get(id,&board)) {
                if(key=="artboardBackground")board.background=v.toInt();
                else if(board.background!=4)return fail(tr("Choose a custom artboard background before editing its RGB values."));
                else if(key=="artboardRed")board.red=v.toDouble()/255;
                else if(key=="artboardGreen")board.green=v.toDouble()/255;
                else board.blue=v.toDouble()/255;
                result=oma_artboard_set_background(id,board.background,board.red,board.green,board.blue);
            }
        }
        else {
            auto s=selection();s[key]=v;
            if(s["artboard"].toBool()) {
                if(key=="x" || key=="y")result=oma_artboard_move(id,s["x"].toInt(),s["y"].toInt());
                else result=oma_artboard_resize(id,s["x"].toInt(),s["y"].toInt(),s["width"].toInt(),s["height"].toInt());
            } else result=oma_workspace_geometry(id,s["x"].toInt(),s["y"].toInt(),s["width"].toInt(),s["height"].toInt());
        }
    }
    if(result)return fail(tr("The operation could not be applied. Check the selected layer and its locks."));
    m_error.clear();emit performed(c);emit edited();emit changed();return true;
}
