#include "rawcontroller.h"
#include "colourpipeline.h"
#include "../core/api/bridge.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QLocale>
#include <QPointer>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace {
// One decoded frame is kept between the dialog and the engine's develop that
// follows it, so accepting the dialog does not decode the file a second time.
// It is dropped as soon as the dialog is done: a 102 MP frame is 612 MB.
struct FrameCache {
    std::mutex mutex;
    QString key;
    std::shared_ptr<const omaraw::Frame> frame;
} frameCache;
QString frameKey(const QString &path) {
    const QFileInfo info(path);
    return info.absoluteFilePath()+QLatin1Char('|')+QString::number(info.size())+QLatin1Char('|')+
        QString::number(info.lastModified().toMSecsSinceEpoch());
}
void dropFrameCache() {
    std::lock_guard<std::mutex> lock(frameCache.mutex);
    frameCache.key.clear();frameCache.frame.reset();
}
constexpr int PROXY_EDGE=2048;

struct Source {std::shared_ptr<const omaraw::Frame> frame;omaraw::Settings settings;int height;};
int developerAccepts(const char *path,void *) {return omaraw::isRawSource(path) ? 1 : 0;}
// Set while a dialog owns the cached frame; the engine's own develops (a
// document reopening with no cache, a RAW that changed on disk) must not
// leave hundreds of megabytes behind them.
bool dialogOwnsFrame=false;
void developerClose(void *source,void *) {
    delete static_cast<Source *>(source);
    if(!dialogOwnsFrame)dropFrameCache();
}
int developerRead(void *source,int y,int rows,float *rgba,void *) {
    auto *s=static_cast<Source *>(source);
    if(!s || !rgba || y<0 || rows<1 || y>s->height-rows)return 1;
    omaraw::render(*s->frame,s->settings,y,rows,rgba);return 0;
}
double rounded(double value,double unit) {return std::round(value/unit)*unit;}

std::shared_ptr<const omaraw::Frame> cachedFrame(const QString &path,QString *error,QString *cacheKey=nullptr) {
    const QString key=frameKey(path);
    if(cacheKey)*cacheKey=key;
    {
        std::lock_guard<std::mutex> lock(frameCache.mutex);
        if(frameCache.key==key && frameCache.frame)return frameCache.frame;
    }
    auto frame=std::make_shared<omaraw::Frame>();std::string why;
    if(!omaraw::decode(path.toStdString(),*frame,why)) {
        if(error)*error=QString::fromStdString(why);
        return {};
    }
    // A worker may finish after its dialog was cancelled. Only the
    // current dialog's finishDecode() is allowed to publish this frame.
    return frame;
}

void *developerOpen(const char *path,const char *settings,int *width,int *height,char *error,int errorSize,void *) {
    const auto parsed=RawController::fromJson(QByteArray(settings));
    if(parsed.version<1 || parsed.version>omaraw::VERSION) {
        if(error && errorSize>0)qstrncpy(error,"This RAW uses an unsupported development version.",errorSize);
        return nullptr;
    }
    QString why;
    auto frame=cachedFrame(QString::fromUtf8(path),&why);
    if(!frame) {
        if(error && errorSize>0)qstrncpy(error,why.toUtf8().constData(),errorSize);
        return nullptr;
    }
    const omaraw::Projection output(*frame,parsed.spatial);
    *width=output.width;*height=output.height;
    return new Source{frame,parsed,*height};
}
}

RawController::RawController(ColourPipeline &colour,QObject *parent):QObject(parent),m_colour(colour) {}
RawController::~RawController() {dropFrameCache();}

void RawController::installDeveloper() {
    oma_raw_set_developer(developerAccepts,developerOpen,developerRead,developerClose,this);
}

QStringList RawController::nameFilters() const {
    QStringList patterns;
    for(const auto &extension:omaraw::rawExtensions())patterns<<QStringLiteral("*.")+QString::fromStdString(extension);
    return patterns;
}
bool RawController::accepts(const QUrl &url) const {
    return url.isLocalFile() && omaraw::isRawSource(url.toLocalFile().toStdString());
}

#include "rawspatial.inc"

QByteArray RawController::toJson(const omaraw::Settings &in) {
    omaraw::Settings s=in;s.clamp();
    // As shot ignores the two numbers, so they must not tell two as-shot settings apart.
    if(s.asShot) {s.temperature=omaraw::Settings().temperature;s.tint=0;}
    // Canonical: keys sorted (QJsonObject does), values rounded to what the
    // controls can express, so equal settings are equal bytes. The engine
    // names its develop cache by these bytes.
    QJsonObject o{{"version",s.version},{"asShot",s.asShot},
        {"temperature",rounded(s.temperature,1)},{"tint",rounded(s.tint,0.01)},{"exposure",rounded(s.exposure,0.01)},
        {"contrast",rounded(s.contrast,0.01)},{"highlights",rounded(s.highlights,0.01)},{"shadows",rounded(s.shadows,0.01)},
        {"whites",rounded(s.whites,0.01)},{"blacks",rounded(s.blacks,0.01)},
        {"vibrance",rounded(s.vibrance,0.01)},{"saturation",rounded(s.saturation,0.01)}};
    if(s.version>=2) {
        QJsonArray curve,mixer;
        for(double value:s.curve)curve.append(rounded(value,.001));
        for(const auto &band:s.mixer)mixer.append(QJsonObject{{"hue",rounded(band.hue,.01)},
            {"saturation",rounded(band.saturation,.01)},{"luminance",rounded(band.luminance,.01)}});
        o.insert("curve",curve);o.insert("mixer",mixer);
    }
    if(s.version>=3)o.insert("spatial",spatialJson(s.spatial,true));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}
omaraw::Settings RawController::fromJson(const QByteArray &json) {
    omaraw::Settings s;
    QJsonParseError error;
    const auto document=QJsonDocument::fromJson(json,&error);
    if(error.error!=QJsonParseError::NoError || !document.isObject()) {s.version=-1;return s;}
    const QJsonObject o=document.object();
    s.version=1; // Old Smart Objects and the original {} replacement defaults.
    auto number=[&](const char *key,double &value) {if(o.value(QLatin1String(key)).isDouble())value=o.value(QLatin1String(key)).toDouble();};
    if(o.contains("version"))s.version=o.value("version").isDouble()?o.value("version").toInt(-1):-1;
    if(o.value(QLatin1String("asShot")).isBool())s.asShot=o.value(QLatin1String("asShot")).toBool();
    number("temperature",s.temperature);number("tint",s.tint);number("exposure",s.exposure);number("contrast",s.contrast);
    number("highlights",s.highlights);number("shadows",s.shadows);number("whites",s.whites);number("blacks",s.blacks);
    number("vibrance",s.vibrance);number("saturation",s.saturation);
    if(s.version>=2) {
        const auto curve=o.value("curve").toArray(),mixer=o.value("mixer").toArray();
        if(curve.size()==5)for(int i=0;i<5;i++)if(curve[i].isDouble())s.curve[i]=curve[i].toDouble();
        if(mixer.size()==8)for(int i=0;i<8;i++) {
            const auto band=mixer[i].toObject();
            if(band.value("hue").isDouble())s.mixer[i].hue=band.value("hue").toDouble();
            if(band.value("saturation").isDouble())s.mixer[i].saturation=band.value("saturation").toDouble();
            if(band.value("luminance").isDouble())s.mixer[i].luminance=band.value("luminance").toDouble();
        }
    }
    if(s.version==3 && !parseSpatial(o.value("spatial").toObject(),s.spatial))s.version=-1;
    s.clamp();return s;
}

QVariantMap RawController::settings() const {
    const bool asShot=m_settings.asShot;
    QVariantList curve,mixer;
    for(double value:m_settings.curve)curve.append(value);
    for(const auto &band:m_settings.mixer)mixer.append(QVariantMap{{"hue",band.hue},{"saturation",band.saturation},{"luminance",band.luminance}});
    QVariantMap result{{"asShot",asShot},
        {"temperature",asShot ? m_asShotTemperature : m_settings.temperature},{"tint",asShot ? m_asShotTint : m_settings.tint},
        {"exposure",m_settings.exposure},{"contrast",m_settings.contrast},{"highlights",m_settings.highlights},
        {"shadows",m_settings.shadows},{"whites",m_settings.whites},{"blacks",m_settings.blacks},
        {"vibrance",m_settings.vibrance},{"saturation",m_settings.saturation},{"curve",curve},{"mixer",mixer}};
    result.insert(spatialJson(m_settings.spatial,false).toVariantMap());
    result.insert("inspecting",m_inspectU>=0);
    if(m_frame) {
        const omaraw::Projection p(*m_frame,m_settings.spatial);
        result.insert("width",p.width);result.insert("height",p.height);
    }
    return result;
}

void RawController::setCurvePoint(int index,double value) {
    if(!ready() || index<0 || index>=5 || !std::isfinite(value))return;
    auto s=m_settings;s.version=std::max(2,s.version);s.curve[index]=value;s=fromJson(toJson(s));
    if(s.curve==m_settings.curve)return;
    m_settings=s;touch();
}
void RawController::setMixer(int band,const QString &control,double value) {
    if(!ready() || band<0 || band>=8 || !std::isfinite(value))return;
    auto s=m_settings;
    if(control==QLatin1String("hue"))s.mixer[band].hue=value;
    else if(control==QLatin1String("saturation"))s.mixer[band].saturation=value;
    else if(control==QLatin1String("luminance"))s.mixer[band].luminance=value;
    else return;
    s.version=std::max(2,s.version);s=fromJson(toJson(s));if(s.mixer==m_settings.mixer)return;
    m_settings=s;touch();
}
void RawController::resetCurve() {
    if(!ready() || m_settings.curve==omaraw::Settings().curve)return;
    m_settings.curve=omaraw::Settings().curve;touch();
}
void RawController::resetMixer() {
    if(!ready() || m_settings.mixer==omaraw::Settings().mixer)return;
    m_settings.mixer={};touch();
}

void RawController::touch() {++m_revision;emit settingsChanged();emit previewChanged();}

void RawController::set(const QString &name,double value) {
    if(!m_active || !std::isfinite(value))return;
    omaraw::Settings s=m_settings;
    if(name==QLatin1String("temperature") || name==QLatin1String("tint")) {
        if(s.asShot) {s.asShot=false;s.temperature=m_asShotTemperature;s.tint=m_asShotTint;}
        (name==QLatin1String("temperature") ? s.temperature : s.tint)=value;
    }
    else if(name==QLatin1String("exposure"))s.exposure=value;
    else if(name==QLatin1String("contrast"))s.contrast=value;
    else if(name==QLatin1String("highlights"))s.highlights=value;
    else if(name==QLatin1String("shadows"))s.shadows=value;
    else if(name==QLatin1String("whites"))s.whites=value;
    else if(name==QLatin1String("blacks"))s.blacks=value;
    else if(name==QLatin1String("vibrance"))s.vibrance=value;
    else if(name==QLatin1String("saturation"))s.saturation=value;
    else {
        for(auto m:spatialSliders)if(name==QLatin1String(m.name)) {
            s.spatial.*m.field=value;updateSpatial(std::move(s.spatial));return;
        }
        return;
    }
    s=fromJson(toJson(s));
    if(s==m_settings)return;
    m_settings=s;touch();
}
void RawController::setAsShot(bool on) {
    if(!m_active || on==m_settings.asShot)return;
    m_settings.asShot=on;
    if(!on) {m_settings.temperature=m_asShotTemperature;m_settings.tint=m_asShotTint;m_settings=fromJson(toJson(m_settings));}
    touch();
}
void RawController::reset() {
    if(!m_active)return;
    m_overlay=-1;m_inspectU=m_inspectV=-1;m_settings=omaraw::Settings();touch();
}
bool RawController::pickNeutral(double u,double v) {
    if(!ready() || !(u>=0 && v>=0 && u<=1 && v<=1))return false;
    double temperature=0,tint=0;
    const auto point=omaraw::Projection(*m_proxy,m_settings.spatial).original(u,v);
    const int x=qRound(point.x*(m_proxy->width-1)),y=qRound(point.y*(m_proxy->height-1));
    if(!omaraw::neutralBalance(*m_proxy,x,y,temperature,tint))return false;
    m_settings.asShot=false;m_settings.temperature=temperature;m_settings.tint=tint;
    m_settings=fromJson(toJson(m_settings));touch();return true;
}

QImage RawController::preview() {
    if(!m_proxy)return {};
    const bool inspect=m_inspectU>=0;
    const auto &frame=inspect?*m_frame:*m_proxy;
    const omaraw::Projection p(frame,m_settings.spatial);
    const int width=inspect?std::min(p.width,480):p.width,height=inspect?std::min(p.height,360):p.height;
    const int x0=std::clamp(int(m_inspectU*p.width)-width/2,0,p.width-width);
    const int y0=std::clamp(int(m_inspectV*p.height)-height/2,0,p.height-height);
    std::vector<float> pixels(size_t(width)*height*4);
    omaraw::renderRegion(frame,m_settings,x0,y0,width,height,pixels.data());
    if(m_overlay>=0 && m_overlay<int(m_settings.spatial.masks.size())) {
        const auto &mask=m_settings.spatial.masks[m_overlay];
        for(int y=0;y<height;y++)for(int x=0;x<width;x++) {
            const auto point=p.original((x+x0+.5)/p.width,(y+y0+.5)/p.height);
            const float w=.65f*p.coverage(mask,point);
            float *pixel=pixels.data()+4*(size_t(y)*width+x);
            pixel[0]=pixel[0]*(1-w)+w;pixel[1]*=1-w;pixel[2]*=1-w;
        }
    }
    return m_colour.render(pixels.data(),width,height);
}

void RawController::adopt(std::shared_ptr<const omaraw::Frame> frame) {
    m_frame=std::move(frame);
    m_proxy=std::make_shared<omaraw::Frame>(omaraw::reduce(*m_frame,PROXY_EDGE));
    omaraw::asShotBalance(*m_frame,m_asShotTemperature,m_asShotTint);
    m_asShotTemperature=rounded(m_asShotTemperature,1);m_asShotTint=rounded(m_asShotTint,0.01);
    const QLocale locale;QStringList parts;
    const QString camera=QStringLiteral("%1 %2").arg(QString::fromStdString(m_frame->make),QString::fromStdString(m_frame->model)).trimmed();
    if(!camera.isEmpty())parts<<camera;
    if(!m_frame->lens.empty())parts<<QString::fromStdString(m_frame->lens);
    if(m_frame->iso>0)parts<<tr("ISO %1").arg(qRound(m_frame->iso));
    if(m_frame->shutter>0)parts<<(m_frame->shutter<1 ? tr("1/%1 s").arg(qRound(1/m_frame->shutter)) : tr("%1 s").arg(locale.toString(m_frame->shutter,'f',1)));
    if(m_frame->aperture>0)parts<<tr("f/%1").arg(locale.toString(m_frame->aperture,'f',1));
    if(m_frame->focal>0)parts<<tr("%1 mm").arg(qRound(m_frame->focal));
    parts<<tr("%1 × %2").arg(m_frame->width).arg(m_frame->height);
    m_cameraInfo=parts.join(QStringLiteral("  ·  "));
}

void RawController::begin(const QString &path,Purpose purpose,int layerId,const omaraw::Settings &settings) {
    m_overlay=-1;m_inspectU=m_inspectV=-1;
    dialogOwnsFrame=true;
    m_active=true;m_busy=true;m_error.clear();m_frame.reset();m_proxy.reset();
    m_path=path;m_fileName=QFileInfo(path).fileName();m_cameraInfo.clear();
    m_purpose=purpose;m_layerId=layerId;m_settings=settings;
    m_documentId=purpose==OpenDocument ? -1 : oma_docs_id(oma_docs_current());
    ++m_ticket;
}
void RawController::finishDecode(quint64 ticket,std::shared_ptr<const omaraw::Frame> frame,const QString &error,const QString &cacheKey) {
    if(ticket!=m_ticket || !m_active)return;
    m_busy=false;
    if(m_settings.version<1 || m_settings.version>omaraw::VERSION) {
        m_error=tr("This RAW uses an unsupported development version.");emit changed();return;
    }
    if(frame) {
        {
            std::lock_guard<std::mutex> lock(frameCache.mutex);
            // Keep the file identity from before decoding, so a file that
            // changed during the job is not cached under its new identity.
            frameCache.key=cacheKey;frameCache.frame=frame;
        }
        adopt(std::move(frame));
    } else m_error=error.isEmpty() ? tr("This camera RAW could not be read.") : error;
    emit changed();touch();
}
bool RawController::loadBlocking(const QString &path,Purpose purpose,int layerId) {
    omaraw::Settings settings;
    if(purpose==EditLayer) {
        if(!oma_layer_is_raw(layerId))return false;
        settings=fromJson(QByteArray(oma_raw_settings(layerId)));
    }
    begin(path,purpose,layerId,settings);
    QString error,key;auto frame=cachedFrame(path,&error,&key);
    finishDecode(m_ticket,frame,error,key);
    return ready();
}

bool RawController::openFile(const QUrl &url,bool asLayer) {
    if(!accepts(url))return false;
    m_queue.append({QFileInfo(url.toLocalFile()).absoluteFilePath(),asLayer});
    if(!m_active)next();
    return true;
}
bool RawController::editLayer(int layerId) {
    if(m_active || !oma_layer_is_raw(layerId))return false;
    const QString path=QString::fromUtf8(oma_smart_link_path(layerId));
    begin(path,EditLayer,layerId,fromJson(QByteArray(oma_raw_settings(layerId))));
    emit changed();emit settingsChanged();emit requested();
    const quint64 ticket=m_ticket;QPointer<RawController> self(this);
    std::thread([self,ticket,path] {
        QString error,key;auto frame=cachedFrame(path,&error,&key);
        QMetaObject::invokeMethod(qApp,[self,ticket,frame,error,key] {if(self)self->finishDecode(ticket,frame,error,key);},Qt::QueuedConnection);
    }).detach();
    return true;
}
void RawController::next() {
    if(m_active || m_queue.isEmpty())return;
    const auto item=m_queue.takeFirst();
    begin(item.first,item.second ? PlaceLayer : OpenDocument,-1,omaraw::Settings());
    emit changed();emit settingsChanged();emit requested();
    const quint64 ticket=m_ticket;QPointer<RawController> self(this);const QString path=item.first;
    std::thread([self,ticket,path] {
        QString error,key;auto frame=cachedFrame(path,&error,&key);
        QMetaObject::invokeMethod(qApp,[self,ticket,frame,error,key] {if(self)self->finishDecode(ticket,frame,error,key);},Qt::QueuedConnection);
    }).detach();
}

bool RawController::apply() {
    if(!ready())return false;
    // Apply errors leave the decoded preview and settings available for retry.
    m_error.clear();
    if(m_purpose!=OpenDocument && m_documentId!=oma_docs_id(oma_docs_current())) {
        m_error=tr("The document this RAW belongs to is no longer in front. Bring it forward and apply again.");
        emit changed();return false;
    }
    const QByteArray json=toJson(m_settings),path=m_path.toUtf8();
    m_busy=true;emit changed();
    const auto read = [&]() -> int {
        switch(m_purpose) {
        case OpenDocument:return oma_raw_open(path.constData(),json.constData());
        case PlaceLayer:return oma_raw_place(path.constData(),json.constData())<0;
        case EditLayer:return oma_raw_update(m_layerId,json.constData());
        }
        return 1;
    };
    const bool failed=m_develop ? !m_develop(m_fileName,m_purpose!=OpenDocument,read) : read()!=0;
    m_busy=false;
    if(failed) {
        m_error=tr("The RAW could not be developed into the document. Your documents have been kept.");
        emit changed();return false;
    }
    m_active=false;m_frame.reset();m_proxy.reset();dialogOwnsFrame=false;dropFrameCache();++m_ticket;
    emit changed();emit applied();
    next();
    return true;
}
void RawController::cancel() {
    if(!m_active)return;
    m_active=false;m_busy=false;m_error.clear();m_frame.reset();m_proxy.reset();dialogOwnsFrame=false;dropFrameCache();++m_ticket;
    emit changed();
    next();
}
