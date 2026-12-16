#include "colorrange.h"
#include "colourpipeline.h"
#include <QBuffer>
#include <QImage>
#include <cmath>
#include <cstdlib>
#include <cstring>

static QString colorRangeUrl(const QImage &image) {
    QByteArray png;QBuffer out(&png);out.open(QIODevice::WriteOnly);
    return image.save(&out,"PNG") ? QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.toBase64()) : QString();
}
ColorRange::ColorRange(ColourPipeline &colour,QObject *parent):QObject(parent),m_colour(colour) {}
ColorRange::~ColorRange(){oma_color_range_end(m_session);}
bool ColorRange::fail(const QString &message){m_error=message;emit changed();return false;}
void ColorRange::cancel() {
    if(m_busy){oma_progress_cancel();return;}
    oma_color_range_end(m_session);m_session=nullptr;m_image.clear();m_preview.clear();m_error.clear();m_options={};emit changed();
}
bool ColorRange::begin(bool merged) {
    if(m_busy)return false;
    cancel();m_options.fuzziness=32;m_options.high=255;
    m_session=oma_color_range_begin(merged);
    if(!m_session)return fail(tr("Finish the current edit and leave Quick Mask first. For layer sampling, select one image layer."));
    int w=0,h=0;float *pixels=oma_color_range_image(m_session,768,&w,&h);
    if(pixels){m_image=colorRangeUrl(m_colour.render(pixels,w,h));free(pixels);}
    if(m_image.isEmpty()){cancel();return fail(tr("Could not create the image preview."));}
    return refresh();
}
bool ColorRange::refresh() {
    int w=0,h=0;unsigned char *mask=oma_color_range_preview(m_session,&m_options,768,&w,&h);
    if(!mask){m_preview.clear();return fail(tr("Could not preview this range. Check the range limits."));}
    m_preview=colorRangeUrl(QImage(mask,w,h,w,QImage::Format_Grayscale8));free(mask);
    if(m_preview.isEmpty())return fail(tr("Could not display the selection preview."));
    m_error.clear();emit changed();return true;
}
bool ColorRange::update(int mode,double fuzziness,double low,double high,bool invert,int operation) {
    if(!m_session || m_busy)return false;
    if(mode<0 || mode>3 || operation<0 || operation>3 || !std::isfinite(fuzziness) || fuzziness<0 || fuzziness>255 ||
       !std::isfinite(low) || !std::isfinite(high) || low<0 || high>255 || low>high)return fail(tr("Use a valid tonal range and fuzziness between 0 and 255."));
    m_options.mode=mode;m_options.fuzziness=fuzziness;m_options.low=low;m_options.high=high;
    m_options.invert=invert;m_options.operation=operation;return refresh();
}
bool ColorRange::sample(double x,double y,int operation) {
    if(!m_session || m_busy || m_options.mode || operation<0 || operation>2)return false;
    float rgb[3];
    if(oma_color_range_sample(m_session,x,y,rgb))return fail(tr("Click a visible pixel inside the image preview."));
    if(operation==0)m_options.positive_count=m_options.negative_count=0;
    int &count=operation==2?m_options.negative_count:m_options.positive_count;
    auto *samples=operation==2?m_options.negative:m_options.positive;
    for(int i=0;i<count;++i)if(!std::memcmp(samples[i],rgb,sizeof rgb))return refresh();
    if(count>=32)return fail(tr("Up to 32 samples of each kind are supported. Clear samples to start again."));
    std::memcpy(samples[count++],rgb,sizeof rgb);return refresh();
}
void ColorRange::clearSamples(){if(m_session && !m_busy){m_options.positive_count=m_options.negative_count=0;refresh();}}
bool ColorRange::apply() {
    if(!canApply())return false;
    m_busy=true;emit changed();const int result=oma_color_range_apply(m_session,&m_options);m_busy=false;
    if(result)return fail(result==2?tr("Cancelled. Your selection is unchanged."):tr("The document changed. Reopen Color Range before applying."));
    cancel();emit applied();return true;
}
