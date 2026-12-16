#include "selectmask.h"
#include "colourpipeline.h"
#include <QBuffer>
#include <QPainter>
#include <cmath>
#include <cstdlib>
#include <vector>

SelectMask::SelectMask(ColourPipeline &colour,QObject *parent):QObject(parent),m_colour(colour) {
    connect(&colour,&ColourPipeline::changed,this,[this]{if(m_session && m_valid && !m_busy)refreshImages();});
}
SelectMask::~SelectMask(){oma_select_mask_end(m_session);}
void SelectMask::cancel() {
    if(m_busy){oma_progress_cancel();return;}
    oma_select_mask_end(m_session);m_session=nullptr;m_valid=false;
    m_source={};m_cutout={};m_mask={};m_preview.clear();m_error.clear();emit changed();
}
bool SelectMask::result(int status) {
    m_valid=status==0;
    if(status==2)m_error=tr("Cancelled. Your document is unchanged.");
    else if(status==3)m_error=tr("Edge refinement needs more working memory. Reduce the image size or increase memory in Preferences.");
    else if(status==4)m_error=tr("Edge refinement needs foreground and background. Reduce Edge radius or mark Keep and Remove areas.");
    else if(status)m_error=tr("Choose one visible image layer, leave Quick Mask and finish any current edit. Groups, clipping stacks and Blend If layers are not supported. If the document changed, reopen Select and Mask.");
    else m_error.clear();
    emit changed();return !status;
}
bool SelectMask::begin() {
    if(m_busy)return false;
    cancel();m_options={0,0,0,0,0,0,16};m_view=0;m_opacity=.5;m_original=false;
    m_session=oma_select_mask_begin();if(!m_session)return result(1);
    m_width=oma_doc_width();m_height=oma_doc_height();return calculate();
}
bool SelectMask::calculate() {
    if(!m_session || m_busy)return false;
    m_busy=true;emit changed();const int status=oma_select_mask_update(m_session,&m_options);m_busy=false;
    if(!result(status))return false;
    refreshImages();return true;
}
bool SelectMask::update(int radius,int smooth,int shift,double feather,double contrast,double cleanup,int colorRadius) {
    if(!m_session || m_busy)return false;
    const OmaSelectMaskOptions next{radius,smooth,shift,feather,contrast,cleanup,colorRadius};
    const bool same=next.radius==m_options.radius && next.smooth==m_options.smooth && next.shift==m_options.shift &&
        next.feather==m_options.feather && next.contrast==m_options.contrast && next.decontaminate==m_options.decontaminate && next.color_radius==m_options.color_radius;
    if(same && m_valid)return true;
    m_options=next;return calculate();
}
bool SelectMask::stroke(const QVariantList &points,double diameter,int mode) {
    if(!m_session || m_busy || points.size()<2 || points.size()%2 || points.size()>20000)return false;
    std::vector<double> xy;xy.reserve(points.size());for(const auto &p:points){bool ok=false;double v=p.toDouble(&ok);if(!ok)return false;xy.push_back(v);}
    if(!result(oma_select_mask_stroke(m_session,xy.data(),int(xy.size()/2),diameter,mode)))return false;
    return calculate();
}
bool SelectMask::undoBrush() {
    if(!m_session || m_busy)return false;
    if(oma_select_mask_undo_brush(m_session))return false;
    return calculate();
}
bool SelectMask::resetBrushes() {
    if(!m_session || m_busy || oma_select_mask_reset_brush(m_session))return false;
    return calculate();
}
void SelectMask::refreshImages() {
    int w=0,h=0;float *source=oma_select_mask_preview(m_session,1,1024,&w,&h);
    if(source){m_source=m_colour.render(source,w,h);free(source);}
    float *cutout=oma_select_mask_preview(m_session,0,1024,&w,&h);
    if(cutout){m_cutout=m_colour.render(cutout,w,h);free(cutout);}
    unsigned char *mask=oma_select_mask_preview_mask(m_session,1024,&w,&h);
    if(mask){m_mask=QImage(mask,w,h,w,QImage::Format_Grayscale8).copy();free(mask);}
    if(m_source.isNull() || m_cutout.isNull() || m_mask.isNull()){result(1);return;}
    renderView();
}
void SelectMask::setView(int mode,double opacity,bool original) {
    if(mode<0 || mode>4 || !std::isfinite(opacity) || opacity<0 || opacity>1)return;
    m_view=mode;m_opacity=opacity;m_original=original;renderView();
}
void SelectMask::renderView() {
    if(m_source.isNull())return;
    QImage image(m_source.size(),QImage::Format_ARGB32_Premultiplied);
    image.fill(m_view==2?Qt::white:Qt::black);
    QPainter painter(&image);
    if(m_view==0 || m_view==3 || m_original)for(int y=0;y<image.height();y+=12)for(int x=0;x<image.width();x+=12)
        painter.fillRect(x,y,12,12,((x/12+y/12)%2)?QColor(125,125,125):QColor(185,185,185));
    if(m_original)painter.drawImage(0,0,m_source);
    else if(m_view==4)painter.drawImage(0,0,m_mask);
    else if(m_view==3) {
        painter.drawImage(0,0,m_source);
        QImage overlay(m_mask.size(),QImage::Format_ARGB32_Premultiplied);
        for(int y=0;y<overlay.height();++y) {
            auto *row=reinterpret_cast<QRgb *>(overlay.scanLine(y));const auto *m=m_mask.constScanLine(y);
            for(int x=0;x<overlay.width();++x){int a=qRound((255-m[x])*m_opacity);row[x]=qRgba(a,0,0,a);}
        }
        painter.drawImage(0,0,overlay);
    }else painter.drawImage(0,0,m_cutout);
    painter.end();QByteArray png;QBuffer out(&png);out.open(QIODevice::WriteOnly);
    m_preview=image.save(&out,"PNG")?QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.toBase64()):QString();
    emit changed();
}
bool SelectMask::apply(int output) {
    if(!canApply())return false;
    m_busy=true;emit changed();const int status=oma_select_mask_apply(m_session,output);m_busy=false;
    if(status){m_error=tr("Could not apply. An existing-layer mask needs an unlocked layer without a mask; colour cleanup needs New layer with mask. Reopen if the document changed.");emit changed();return false;}
    cancel();emit applied();return true;
}
