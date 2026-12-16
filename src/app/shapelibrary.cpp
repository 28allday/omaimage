#include "shapelibrary.h"
#include "../core/api/bridge.h"
#include <QSettings>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QPainter>
#include <QUuid>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <vector>

ShapeLibrary::ShapeLibrary(QObject *parent) : QObject(parent)
{
    m_file=QFileInfo(QSettings().fileName()).dir().filePath("shapes.json");
    QFile f(m_file);if(!f.exists())return;
    if(!f.open(QIODevice::ReadOnly) || f.size()>16*1024*1024) {m_loadFailed=true;fail(tr("Could not read the shape library. Check the library file before saving changes."));return;}
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);
    const auto root=doc.object();const auto entries=root.value("shapes").toArray().toVariantList();QSet<QString> ids,names;
    bool valid=parse.error==QJsonParseError::NoError && root.value("version").toInt()==1 && root.value("shapes").isArray() && entries.size()<=512;
    for(const auto &v:entries) {
        const auto e=v.toMap();const auto id=e.value("id").toString(),name=e.value("name").toString();
        const double aspect=e.value("aspect").toDouble();
        valid=valid && !QUuid(id).isNull() && !ids.contains(id) && !names.contains(name.toCaseFolded()) && std::isfinite(aspect) && aspect>0 && aspect<=1e9 && validName(name,e.value("group").toString()) && validGeometry(e.value("contours").toList());
        ids.insert(id);names.insert(name.toCaseFolded());
    }
    if(!valid) {m_loadFailed=true;fail(tr("The shape library is damaged or uses an unsupported format. The existing file has been kept."));return;}
    m_entries=entries;if(!entries.isEmpty())m_current=entries.first().toMap().value("id").toString();m_error.clear();
}

QVariantMap ShapeLibrary::entry(const QString &id) const {
    for(const auto &v:m_entries)if(v.toMap().value("id").toString()==id)return v.toMap();return {};
}
QVariantList ShapeLibrary::entries() const {
    QVariantList result;
    for(const auto &v:m_entries) {auto e=v.toMap();e.remove("contours");result<<e;}
    std::sort(result.begin(),result.end(),[](const QVariant &a,const QVariant &b){return a.toMap().value("name").toString().localeAwareCompare(b.toMap().value("name").toString())<0;});
    return result;
}
QString ShapeLibrary::currentName() const {return entry(m_current).value("name").toString();}
QVariantList ShapeLibrary::currentGeometry() const {return entry(m_current).value("contours").toList();}
bool ShapeLibrary::fail(const QString &e) {m_error=e;emit changed();return false;}
bool ShapeLibrary::select(const QString &id) {if(entry(id).isEmpty())return false;m_current=id;if(!m_loadFailed)m_error.clear();emit changed();return true;}
bool ShapeLibrary::validName(const QString &name,const QString &group,const QString &except) {
    if(name.trimmed().isEmpty() || name.toUtf8().size()>255 || group.toUtf8().size()>120 || name.contains('\n') || name.contains('\r') || group.contains('\n') || group.contains('\r'))
        return fail(tr("Enter a name of up to 255 UTF-8 bytes and a group of up to 120, each on one line."));
    for(const auto &v:m_entries) {const auto e=v.toMap();if(e.value("id").toString()!=except && e.value("name").toString().compare(name,Qt::CaseInsensitive)==0)return fail(tr("A shape already has this name. Choose another name."));}
    return true;
}
bool ShapeLibrary::validGeometry(const QVariantList &contours) {
    if(contours.isEmpty() || contours.size()>256)return false;qsizetype total=0;
    for(const auto &c:contours) {
        const auto p=c.toMap().value("points").toList();total+=p.size();
        if(p.size()<12 || p.size()%6 || total>120000)return false;
        for(const auto &v:p) {bool ok=false;const double n=v.toDouble(&ok);if(!ok || !std::isfinite(n) || std::abs(n)>10000)return false;}
    }
    return true;
}
QPainterPath ShapeLibrary::path(const QVariantList &contours) {
    QPainterPath path;path.setFillRule(Qt::WindingFill);
    for(const auto &v:contours) {
        const auto c=v.toMap();const auto p=c.value("points").toList();if(p.size()<12 || p.size()%6)continue;
        auto at=[&](int i){return QPointF(p[i].toDouble(),p[i+1].toDouble());};
        path.moveTo(at(2));for(int i=6;i<p.size();i+=6)path.cubicTo(at(i-2),at(i),at(i+2));
        if(c.value("closed").toBool()) {path.cubicTo(at(p.size()-2),at(0),at(2));path.closeSubpath();}
    }
    return path;
}
bool ShapeLibrary::save(const QVariantList &entries,const QString &selected) {
    if(m_loadFailed)return fail(tr("Repair or restore the existing shape library before saving changes."));
    if(entries.size()>512)return fail(tr("The library can hold up to 512 shapes."));
    const QByteArray data=QJsonDocument(QJsonObject{{"version",1},{"shapes",QJsonArray::fromVariantList(entries)}}).toJson(QJsonDocument::Compact);
    if(data.size()>16*1024*1024)return fail(tr("The shape library is full. Remove unused shapes before adding more."));
    QSaveFile file(m_file);
    if(!QDir().mkpath(QFileInfo(m_file).absolutePath()) || !file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit())
        return fail(tr("Could not save the shape library. Check that its folder is writable and try again. Your existing shapes are unchanged."));
    m_entries=entries;m_current=selected;m_error.clear();++m_revision;emit changed();return true;
}
QVariantMap ShapeLibrary::captureGeometry(bool fromLayer,QString &error) const {
    error.clear();
    auto reject=[&](const QString &message)->QVariantMap {error=message;return {};};
    int id=fromLayer ? oma_vector_path(oma_layer_selected_id()) : -1;
    if(!fromLayer)for(int i=0;i<oma_path_count();++i)if(oma_path_is_selected(oma_path_at(i))) {id=oma_path_at(i);break;}
    if(id<0)return reject(fromLayer ? tr("Select an editable shape layer first.") : tr("Select a path first."));
    QVariantList contours;const int count=oma_path_stroke_count(id);int total=0;
    if(count<1 || count>256)return reject(tr("Choose a nonempty path with up to 256 contours."));
    for(int i=0;i<count;++i) {
        int n=0,closed=0;double *xy=oma_shape_contour(id,i,&n,&closed);
        if(!xy)return reject(tr("This path contains an empty or unsupported contour."));
        total+=n;bool valid=total<=60000;QVariantList points;
        for(int j=0;j<n*2;++j) {valid=valid && std::isfinite(xy[j]) && std::abs(xy[j])<=1e9;points<<xy[j];}oma_free(xy);
        if(!valid)return reject(tr("This path is too complex or has invalid coordinates."));
        contours<<QVariantMap{{"points",points},{"closed",bool(closed)}};
    }
    // Normalize exact cubic geometry to its visual bounds, preserving holes and open contours.
    const QRectF bounds=path(contours).boundingRect();
    const double w=std::max(bounds.width(),1.0),h=std::max(bounds.height(),1.0);
    for(auto &v:contours) {
        auto c=v.toMap();auto p=c.value("points").toList();
        for(int i=0;i<p.size();i+=2) {p[i]=(p[i].toDouble()-bounds.x())/w;p[i+1]=(p[i+1].toDouble()-bounds.y())/h;}
        c["points"]=p;v=c;
    }
    if(!validGeometry(contours))return reject(tr("This path is too complex or has invalid coordinates."));
    return {{"version",1},{"aspect",w/h},{"contours",contours}};
}
QVariantMap ShapeLibrary::captureSources() {
    QVariantList sources,errors;
    for(bool layer:{true,false}) {QString error;sources<<captureGeometry(layer,error);errors<<error;}
    m_error.clear();emit changed();return {{"sources",sources},{"errors",errors}};
}
QVariantMap ShapeLibrary::entryDraft(const QString &id) const {
    const auto value=entry(id);if(value.isEmpty())return {};
    return {{"version",1},{"aspect",value.value("aspect")},{"contours",value.value("contours")}};
}
bool ShapeLibrary::validDraft(const QVariantMap &draft) const {
    auto number=[](const QVariant &v) {
        switch(v.metaType().id()) {
        case QMetaType::Double:case QMetaType::Float:case QMetaType::Int:case QMetaType::UInt:
        case QMetaType::LongLong:case QMetaType::ULongLong:return true;
        default:return false;
        }
    };
    if(!number(draft.value("version")) || draft.value("version").toDouble()!=1 ||
       !number(draft.value("aspect")) || draft.value("contours").metaType().id()!=QMetaType::QVariantList)return false;
    const double aspect=draft.value("aspect").toDouble();const auto contours=draft.value("contours").toList();
    if(!std::isfinite(aspect) || aspect<=0 || aspect>1e9 || !validGeometry(contours))return false;
    for(const auto &value:contours) {
        if(value.metaType().id()!=QMetaType::QVariantMap)return false;
        const auto c=value.toMap();
        if(c.value("closed").metaType().id()!=QMetaType::Bool || c.value("points").metaType().id()!=QMetaType::QVariantList)return false;
        for(const auto &point:c.value("points").toList())if(!number(point))return false;
    }
    return true;
}
bool ShapeLibrary::saveDraft(const QVariantMap &draft,const QString &rawName,const QString &rawGroup) {
    if(!validDraft(draft))return fail(tr("The captured shape is incomplete or invalid. Choose another source."));
    const QString name=rawName.trimmed(),group=rawGroup.trimmed();if(!validName(name,group))return false;
    const QString key=QUuid::createUuid().toString(QUuid::WithoutBraces);auto all=m_entries;
    all<<QVariantMap{{"id",key},{"name",name},{"group",group},{"aspect",draft.value("aspect")},{"contours",draft.value("contours")}};return save(all,key);
}
bool ShapeLibrary::capture(const QString &rawName,const QString &rawGroup,bool fromLayer) {
    if(!validName(rawName.trimmed(),rawGroup.trimmed()))return false;
    QString error;const auto draft=captureGeometry(fromLayer,error);
    return draft.isEmpty() ? fail(error) : saveDraft(draft,rawName,rawGroup);
}
bool ShapeLibrary::rename(const QString &id,const QString &rawName,const QString &rawGroup) {
    const QString name=rawName.trimmed(),group=rawGroup.trimmed();if(entry(id).isEmpty() || !validName(name,group,id))return false;
    auto all=m_entries;for(auto &v:all) {auto e=v.toMap();if(e.value("id").toString()==id) {e["name"]=name;e["group"]=group;v=e;}}
    return save(all,id);
}
bool ShapeLibrary::duplicate(const QString &id,const QString &rawName,const QString &rawGroup) {
    const QString name=rawName.trimmed(),group=rawGroup.trimmed();auto e=entry(id);if(e.isEmpty() || !validName(name,group))return false;
    const QString key=QUuid::createUuid().toString(QUuid::WithoutBraces);e["id"]=key;e["name"]=name;e["group"]=group;auto all=m_entries;all<<e;return save(all,key);
}
bool ShapeLibrary::remove(const QString &id) {
    if(entry(id).isEmpty())return false;QVariantList all;for(const auto &v:m_entries)if(v.toMap().value("id").toString()!=id)all<<v;
    return save(all,m_current==id ? (all.isEmpty() ? QString() : all.first().toMap().value("id").toString()) : m_current);
}
int ShapeLibrary::place(double x,double y,double w,double h,bool fill,bool stroke,double sw) {
    const auto contours=currentGeometry();if(!validGeometry(contours)) {fail(tr("Choose a shape from the library first."));return -1;}
    std::vector<double> xy;std::vector<int> counts,closed;
    for(const auto &v:contours) {const auto c=v.toMap();const auto p=c.value("points").toList();counts.push_back(p.size()/2);closed.push_back(c.value("closed").toBool());for(const auto &n:p)xy.push_back(n.toDouble());}
    return oma_shape_custom(xy.data(),counts.data(),closed.data(),counts.size(),currentName().toUtf8().constData(),x,y,w,h,fill,stroke,sw);
}
QImage ShapeLibrary::preview(const QString &id) const {
    QImage image(480,360,QImage::Format_ARGB32_Premultiplied);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape=path(entry(id).value("contours").toList());
    if(!shape.isEmpty()) {
        const double aspect=entry(id).value("aspect",1.).toDouble();QTransform original;original.scale(aspect,1);shape=original.map(shape);
        const auto box=shape.boundingRect();const double scale=std::min(432/std::max(box.width(),.001),312/std::max(box.height(),.001));
        p.translate(240,180);p.scale(scale,scale);p.translate(-box.center());QPen pen(QColor("#c6d0e0"),3/scale);p.setPen(pen);p.setBrush(QColor("#90a4be"));p.drawPath(shape);
    }
    return image;
}
