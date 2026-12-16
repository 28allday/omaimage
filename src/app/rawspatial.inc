// Included from rawcontroller.cpp. These are the only Qt conversions for
// the spatial parameters. Use the same names in the saved JSON and QML.
namespace {
using Spatial=omaraw::Spatial;
using LocalMask=omaraw::LocalMask;
template<class T> struct SliderMember {const char *name;double T::*field;};
constexpr SliderMember<Spatial> spatialSliders[]={
    {"angle",&Spatial::angle},{"left",&Spatial::left},{"top",&Spatial::top},
    {"right",&Spatial::right},{"bottom",&Spatial::bottom},
    {"distortion",&Spatial::distortion},{"vignette",&Spatial::vignette},
    {"redFringe",&Spatial::redFringe},{"blueFringe",&Spatial::blueFringe},
    {"sharpen",&Spatial::sharpen},{"radius",&Spatial::radius},{"masking",&Spatial::masking},
    {"lumaNoise",&Spatial::lumaNoise},{"colourNoise",&Spatial::colourNoise}
};
constexpr SliderMember<LocalMask> maskSliders[]={
    {"x",&LocalMask::x},{"y",&LocalMask::y},{"endX",&LocalMask::endX},{"endY",&LocalMask::endY},
    {"exposure",&LocalMask::exposure},{"contrast",&LocalMask::contrast},{"saturation",&LocalMask::saturation},
    {"warmth",&LocalMask::warmth},{"feather",&LocalMask::feather}
};
QJsonObject spatialJson(const Spatial &s,bool includeGrid) {
    QJsonObject o{{"turns",s.turns},{"profile",QString::fromStdString(s.lens.name)}};
    for(auto m:spatialSliders)o.insert(QLatin1String(m.name),rounded(s.*m.field,.01));
    QJsonArray masks;
    for(const auto &mask:s.masks) {
        QJsonObject entry{{"radial",mask.radial},{"invert",mask.invert}};
        for(auto m:maskSliders)entry.insert(QLatin1String(m.name),rounded(mask.*m.field,.000001));
        masks.append(entry);
    }
    o.insert("masks",masks);
    if(includeGrid && !s.lens.grid.empty()) {
        QByteArray bytes;QDataStream stream(&bytes,QIODevice::WriteOnly);
        stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
        for(const auto &node:s.lens.grid)for(float value:node)stream<<value;
        o.insert("calibration",QString::fromLatin1(bytes.toBase64()));
    }
    return o;
}
bool parseSpatial(const QJsonObject &o,Spatial &s) {
    s.turns=o["turns"].toInt(-1);
    if(s.turns<0 || s.turns>3 || !o["profile"].isString() || !o["masks"].isArray())return false;
    for(auto m:spatialSliders) {
        const auto v=o[QLatin1String(m.name)];
        if(!v.isDouble())return false;
        s.*m.field=v.toDouble();
    }
    const auto masks=o["masks"].toArray();
    if(masks.size()>Spatial::maxMasks)return false;
    for(const auto &value:masks) {
        if(!value.isObject())return false;
        const auto entry=value.toObject();LocalMask mask;
        if(!entry["radial"].isBool() || !entry["invert"].isBool())return false;
        mask.radial=entry["radial"].toBool();mask.invert=entry["invert"].toBool();
        for(auto m:maskSliders) {
            const auto v=entry[QLatin1String(m.name)];
            if(!v.isDouble())return false;
            mask.*m.field=v.toDouble();
        }
        s.masks.push_back(mask);
    }
    s.lens.name=o["profile"].toString().toStdString();
    if(!s.lens.name.empty() || o.contains("calibration")) {
        constexpr int n=omaraw::Calibration::side;
        const QString encoded=o["calibration"].toString();
        if(encoded.size()>n*n*40)return false;
        const auto bytes=QByteArray::fromBase64(encoded.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
        if(bytes.size()!=n*n*7*4)return false;
        QDataStream stream(bytes);stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
        s.lens.grid.resize(n*n);
        for(auto &node:s.lens.grid)for(float &value:node)stream>>value;
        if(stream.status()!=QDataStream::Ok || !s.lens.valid())return false;
    }
    return true;
}
}

void RawController::updateSpatial(Spatial spatial) {
    if(!ready())return;
    spatial.clamp();
    if(spatial==m_settings.spatial)return;
    auto s=m_settings;s.spatial=std::move(spatial);s.version=3;
    m_settings=fromJson(toJson(s));touch();
}
QStringList RawController::lensProfiles(const QString &search) const {
    QStringList choices;
    if(ready())for(const auto &name:omaraw::lensProfiles(*m_frame,search.trimmed().toStdString()))
        choices<<QString::fromStdString(name);
    choices.removeDuplicates();
    return choices;
}
bool RawController::selectLens(const QString &name) {
    if(!ready())return false;
    auto s=m_settings.spatial;
    s.lens=omaraw::calibrate(*m_frame,name.toStdString());
    if(!name.isEmpty() && !s.lens.valid())return false;
    updateSpatial(std::move(s));return true;
}
void RawController::rotate(int direction) {
    auto s=m_settings.spatial;
    for(int i=0;i<(direction%4+4)%4;i++) {
        ++s.turns;
        const double l=s.left;
        s.left=s.bottom;s.bottom=s.right;s.right=s.top;s.top=l;
    }
    updateSpatial(std::move(s));
}
void RawController::crop(double x,double y,double endX,double endY) {
    if(!(x>=0 && x<=1 && y>=0 && y<=1 && endX>=0 && endX<=1 && endY>=0 && endY<=1))return;
    auto s=m_settings.spatial;
    const double w=100-s.left-s.right,h=100-s.top-s.bottom;
    if(std::abs(x-endX)*w<1 || std::abs(y-endY)*h<1)return;
    s.left+=std::min(x,endX)*w;s.top+=std::min(y,endY)*h;
    s.right+=(1-std::max(x,endX))*w;s.bottom+=(1-std::max(y,endY))*h;
    updateSpatial(std::move(s));
}
void RawController::resetSpatial(const QString &section) {
    auto s=m_settings.spatial;
    if(section=="crop") {s.turns=0;s.angle=s.left=s.top=s.right=s.bottom=0;}
    if(section=="detail") {s.sharpen=s.masking=s.lumaNoise=s.colourNoise=0;s.radius=1;}
    if(section=="optics") {s.distortion=s.vignette=s.redFringe=s.blueFringe=0;s.lens={};}
    updateSpatial(std::move(s));
}
void RawController::drawMask(int index,bool radial,double x,double y,double endX,double endY) {
    if(!ready() || !(x>=0 && x<=1 && y>=0 && y<=1 && endX>=0 && endX<=1 && endY>=0 && endY<=1))return;
    auto s=m_settings.spatial;
    if(index<0 || index>int(s.masks.size()) || index>=Spatial::maxMasks)return;
    const omaraw::Projection p(*m_frame,s);
    const auto start=p.original(x,y),finish=p.original(endX,endY);
    if(std::hypot(start.x-finish.x,start.y-finish.y)<.002)return;
    if(index==int(s.masks.size())) {s.masks.emplace_back();s.masks.back().exposure=.5;}
    auto &m=s.masks[index];m.radial=radial;
    m.x=start.x;m.y=start.y;m.endX=finish.x;m.endY=finish.y;
    updateSpatial(std::move(s));
}
void RawController::setMask(int index,const QString &name,double value) {
    auto s=m_settings.spatial;
    if(index<0 || index>=int(s.masks.size()) || !std::isfinite(value))return;
    auto &mask=s.masks[index];
    for(auto m:maskSliders)if(name==QLatin1String(m.name))mask.*m.field=value;
    if(name=="invert")mask.invert=value!=0;
    updateSpatial(std::move(s));
}
void RawController::removeMask(int index) {
    auto s=m_settings.spatial;
    if(index<0 || index>=int(s.masks.size()))return;
    s.masks.erase(s.masks.begin()+index);m_overlay=-1;
    updateSpatial(std::move(s));
}
void RawController::showMask(int index) {
    if(index<0 || index>=int(m_settings.spatial.masks.size()))index=-1;
    if(m_overlay!=index) {m_overlay=index;touch();}
}
void RawController::inspectDetail(double u,double v) {
    if(!ready() || !(u>=0 && u<=1 && v>=0 && v<=1))return;
    m_inspectU=u;m_inspectV=v;touch();
}
void RawController::fitPreview() {
    if(m_inspectU>=0) {m_inspectU=m_inspectV=-1;touch();}
}
