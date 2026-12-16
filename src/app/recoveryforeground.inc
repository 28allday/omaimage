#include <QtEndian>
namespace {
// Raw trimap bytes: a 24 MP float mask is 96 MB; the file itself is
// compressed and a three-valued mask shrinks to almost nothing.
constexpr qint64 maximumTrimap=256*1024*1024;
int trimapBytesPerPixel(const QString &format) {
    static const QHash<QString,int> table{{"Y u8",1},{"Y u16",2},{"Y u32",4},{"Y half",2},{"Y float",4},{"Y double",8}};
    return table.value(format,0);
}
struct ForegroundIntOption { const char *name; int minimum,maximum; };
const ForegroundIntOption foregroundIntOptions[] = {
    {"operation",0,3},{"draw-mode",0,2},{"preview-mode",0,1},{"stroke-width",1,6000},
    {"engine",0,1},{"levels",1,10},{"active-levels",1,10},{"iterations",1,10}
};
QJsonObject foregroundOptions() {
    QJsonObject result;
    for(const auto &option:foregroundIntOptions) {
        int value=0;if(oma_ts_option_get_int(option.name,&value))return {};
        result[QLatin1String(option.name)]=value;
    }
    for(const char *name:{"antialias","feather"}) {
        int value=0;if(oma_ts_option_get_bool(name,&value))return {};
        result[QLatin1String(name)]=bool(value);
    }
    double radius=0;if(oma_ts_option_get_double("feather-radius",&radius))return {};
    result["feather-radius"]=radius;return result;
}
bool validForegroundOptions(const QJsonObject &options) {
    if(options.size()!=11)return false;
    for(const auto &option:foregroundIntOptions) {
        const auto value=options[QLatin1String(option.name)];
        if(!value.isDouble() || value.toDouble()!=value.toInt(-1) ||
           value.toInt()<option.minimum || value.toInt()>option.maximum)return false;
    }
    for(const char *name:{"antialias","feather"})if(!options[QLatin1String(name)].isBool())return false;
    const auto radius=options["feather-radius"];
    return radius.isDouble() && std::isfinite(radius.toDouble()) && radius.toDouble()>=0 && radius.toDouble()<=100;
}
bool applyForegroundOptions(const QJsonObject &options) {
    if(!validForegroundOptions(options))return false;
    for(const auto &option:foregroundIntOptions)
        if(oma_ts_option_set_int(option.name,options[QLatin1String(option.name)].toInt()))return false;
    for(const char *name:{"antialias","feather"})
        if(oma_ts_option_set_bool(name,options[QLatin1String(name)].toBool()))return false;
    return !oma_ts_option_set_double("feather-radius",options["feather-radius"].toDouble()) && foregroundOptions()==options;
}
QString foregroundCapsuleToken(QJsonObject capsule) {
    capsule.remove("blob");
    return capsule.isEmpty() ? QString{} : QString::fromUtf8(QJsonDocument(capsule).toJson(QJsonDocument::Compact));
}
bool validForegroundState(const QJsonObject &state,int document,const QString &revision,bool requireBlob) {
    const auto native=state["native"].toObject();
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    const auto keys=state.keys();
    QStringList withBlob{"blob","extent","format","layer","native","raw","state","strokes","version"};
    QStringList without{"extent","format","layer","native","raw","state","strokes","version"};
    const int version=state["version"].toInt();
    if(version==2) {withBlob<<"options";without<<"options";withBlob.sort();without.sort();}
    if((version!=1 && version!=2) || (version==2 && (!state["options"].isObject() || !validForegroundOptions(state["options"].toObject()))) || (keys!=withBlob && (requireBlob || keys!=without)) ||
       native.keys()!=QStringList{"document","revision","stack"} ||
       !native["document"].isDouble() || native["document"].toInt(-1)!=document ||
       native["revision"].toString()!=revision || !digits.match(revision).hasMatch() ||
       native["stack"].toInt(-1)!=1 || (state["state"].toInt(-1)!=1 && state["state"].toInt(-1)!=2) ||
       !state["extent"].isArray() || state["extent"].toArray().size()!=4 ||
       !state["strokes"].isArray() || state["strokes"].toArray().size()!=2 ||
       !state["layer"].isArray() || state["layer"].toArray().isEmpty() || state["layer"].toArray().size()>128 ||
       trimapBytesPerPixel(state["format"].toString())==0)return false;
    const auto extent=state["extent"].toArray();
    for(const auto &v:extent)if(!v.isDouble() || v.toDouble()!=v.toInt(-1))return false;
    if(std::abs(extent[0].toInt())>1000000 || std::abs(extent[1].toInt())>1000000 ||
       extent[2].toInt()<2 || extent[2].toInt()>65536 || extent[3].toInt()<2 || extent[3].toInt()>65536)return false;
    const qint64 raw=qint64(extent[2].toInt())*extent[3].toInt()*trimapBytesPerPixel(state["format"].toString());
    if(!state["raw"].isDouble() || state["raw"].toDouble()!=double(raw) || raw>maximumTrimap)return false;
    for(const auto &v:state["strokes"].toArray())if(!v.isDouble() || v.toDouble()!=v.toInt(-1) || v.toInt(-1)<0 || v.toInt()>(1<<20))return false;
    for(const auto &v:state["layer"].toArray())if(!v.isDouble() || v.toDouble()!=v.toInt(-1) || v.toInt(-1)<0)return false;
    if(!keys.contains("blob"))return true;
    const auto blob=state["blob"].toObject();
    return blob.keys()==QStringList{"bytes","file","sha256"} && trimapName.match(blob["file"].toString()).hasMatch() &&
        digestText.match(blob["sha256"].toString()).hasMatch() && blob["bytes"].isDouble() &&
        blob["bytes"].toDouble()>0 && blob["bytes"].toDouble()<=maximumTrimap && blob["bytes"].toDouble()==qint64(blob["bytes"].toDouble());
}
}

QString SessionRecovery::foregroundToken() const {
    return foregroundCapsuleToken(foregroundState());
}
QJsonObject SessionRecovery::foregroundState() const {
    const int current=oma_docs_current();
    int state=0,x=0,y=0,w=0,h=0,bpp=0,undo=0,redo=0;const char *format=nullptr;
    if(current<0 || oma_ts_fg_get(&state,&x,&y,&w,&h,&bpp,&format,&undo,&redo) || !format)return {};
    int indexes[128];const int depth=oma_layer_index_path(oma_layer_selected_id(),indexes,128);
    if(depth<1)return {};
    QJsonArray layer;for(int i=0;i<depth;++i)layer.append(indexes[i]);
    return QJsonObject{{"version",2},{"options",foregroundOptions()},{"state",state},{"extent",QJsonArray{x,y,w,h}},
        {"format",QString::fromUtf8(format)},{"raw",double(qint64(w)*h*bpp)},{"strokes",QJsonArray{undo,redo}},{"layer",layer},
        {"native",QJsonObject{{"document",oma_docs_id(current)},
            {"revision",QString::number(oma_docs_revision(current))},{"stack",1}}}};
}
// The capsule carries its mask file only once that file exists for this
// exact trimap; a poll comparing it to the record then sees a change only
// when the trimap itself changed.
QJsonObject SessionRecovery::foregroundUi(int index,QString &error) const {
    error.clear();
    if(index!=oma_docs_current())return {};
    if(oma_ts_pending_kind()==OMA_TS_PENDING_DRAG)
        {error=tr("Finish the current canvas stroke before copying the unfinished foreground selection.");return {};}
    auto state=foregroundState();
    if(state.isEmpty())return {};
    if(!validForegroundState(state,oma_docs_id(index),QString::number(oma_docs_revision(index)),false))
        {error=tr("The unfinished foreground selection could not be copied.");return {};}
    if(!m_foregroundBlob.isEmpty() && m_foregroundBlobToken==foregroundCapsuleToken(state))state["blob"]=m_foregroundBlob;
    return state;
}
QJsonObject SessionRecovery::currentForegroundRecord(QJsonObject record) const {
    if(record.contains("foreground") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       foregroundCapsuleToken(record["foreground"].toObject())!=foregroundToken()))record.remove("foreground");
    return record;
}
// Write the trimap beside the snapshot: compressed, private, verified, then
// remembered against its token so the next checkpoint reuses it.
bool SessionRecovery::attachForegroundBlob(QJsonObject &capsule,QString &newFile) {
    newFile.clear();
    const qint64 raw=qint64(capsule["raw"].toDouble());
    QByteArray pixels(int(raw),Qt::Uninitialized);
    if(raw<=0 || raw>maximumTrimap || oma_ts_fg_read(pixels.data(),size_t(raw)))
        return fail(tr("The unfinished foreground selection could not be copied."));
    const QStorageInfo storage(m_directory);
    if(storage.isValid() && storage.bytesAvailable()<64*1024*1024)
        return fail(tr("Recovery storage has less than 64 MB free. Earlier snapshots have been kept."));
    const QByteArray data=qCompress(pixels,6);
    if(data.isEmpty() || data.size()>maximumTrimap)return fail(tr("The unfinished foreground selection exceeds the recovery limit."));
    newFile="trimap-"+uuid()+".bin";QFile file(m_directory+"/"+newFile);
    if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly))return fail(tr("A private mask recovery file could not be created."));
    if(!file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) || file.write(data)!=data.size() || !file.flush() || ::fsync(file.handle())) {
        file.close();QFile::remove(file.fileName());return fail(tr("The mask recovery file could not be saved. Earlier copies have been kept."));
    }
    file.close();const auto hash=digest(file.fileName(),true);
    if(hash.isEmpty() || !syncDirectory(m_directory)) {QFile::remove(file.fileName());return fail(tr("The mask recovery file could not be verified. Earlier copies have been kept."));}
    m_foregroundBlob=QJsonObject{{"file",newFile},{"bytes",data.size()},{"sha256",QString::fromLatin1(hash)}};
    m_foregroundBlobToken=foregroundCapsuleToken(capsule);
    capsule["blob"]=m_foregroundBlob;
    return true;
}
bool SessionRecovery::restoreForeground(const QJsonObject &state,const QString &directory,QString &error) {
    if(state.isEmpty())return true;
    if(!oma_ts_enabled()) {
        error=tr("Foreground select is unavailable in this session, so the unfinished foreground selection could not be restored. The earlier session has been kept.");return false;
    }
    const auto blob=state["blob"].toObject();
    QFile file(directory+"/"+blob["file"].toString());
    if(QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly) || file.size()!=qint64(blob["bytes"].toDouble())) {
        error=tr("The mask recovery file is missing or damaged. The earlier session has been kept.");return false;
    }
    const QByteArray pixels=qUncompress(file.read(maximumTrimap+1));
    if(pixels.isEmpty() || pixels.size()!=qint64(state["raw"].toDouble())) {
        error=tr("The mask recovery file does not match its capsule. The earlier session has been kept.");return false;
    }
    if(!m_transformTool || !m_transformTool(OMA_TOOL_FGSELECT)) {
        error=tr("Foreground select could not be selected, so the unfinished foreground selection was not restored. The earlier session has been kept.");return false;
    }
    const auto path=state["layer"].toArray();int indexes[128];
    for(int i=0;i<path.size() && i<128;++i)indexes[i]=path[i].toInt();
    const int layer=oma_layer_from_index_path(indexes,path.size());
    if(layer<0 || oma_layer_select(layer)) {
        error=tr("The layer the foreground selection belonged to is no longer there. The earlier session has been kept.");return false;
    }
    // Restore controls before rebuilding a preview: the matting algorithm,
    // iteration count and feather settings determine the resulting pixels.
    const auto priorOptions=foregroundOptions();
    if(state["version"].toInt()==2 && !applyForegroundOptions(state["options"].toObject())) {
        applyForegroundOptions(priorOptions);
        error=tr("The foreground selection settings could not be restored. The earlier session has been kept.");return false;
    }
    const auto extent=state["extent"].toArray();
    char why[512]={};
    if(const int code=oma_ts_fg_restore(state["state"].toInt(),extent[0].toInt(),extent[1].toInt(),extent[2].toInt(),extent[3].toInt(),
                                        state["format"].toString().toUtf8().constData(),pixels.constData(),size_t(pixels.size()),why,sizeof why)) {
        rollbackForeground();
        if(state["version"].toInt()==2)applyForegroundOptions(priorOptions);
        const QString detail=QString::fromUtf8(why);
        error=detail.isEmpty()
            ? tr("The unfinished foreground selection could not be restored (step %1). The earlier session has been kept.").arg(code)
            : tr("The unfinished foreground selection could not be restored: %1. The earlier session has been kept.").arg(detail);
        return false;
    }
    // Prove the tool holds exactly the captured mask, byte for byte.
    int back=0,x=0,y=0,w=0,h=0,bpp=0;const char *format=nullptr;
    QByteArray check(pixels.size(),Qt::Uninitialized);
    if(oma_ts_fg_get(&back,&x,&y,&w,&h,&bpp,&format,nullptr,nullptr) || back!=state["state"].toInt() ||
       x!=extent[0].toInt() || y!=extent[1].toInt() || w!=extent[2].toInt() || h!=extent[3].toInt() ||
       !format || QString::fromUtf8(format)!=state["format"].toString() ||
       oma_ts_fg_read(check.data(),size_t(check.size())) || check!=pixels ||
       (state["version"].toInt()==2 && foregroundOptions()!=state["options"].toObject())) {
        rollbackForeground();
        if(state["version"].toInt()==2)applyForegroundOptions(priorOptions);
        error=tr("The restored foreground selection does not match its document snapshot. The earlier session has been kept.");return false;
    }
    return true;
}
void SessionRecovery::rollbackForeground() {
    // Escape leaves the preview, then abandons the trimap: the two steps a
    // user takes to put the tool down.
    for(int i=0;i<2 && oma_ts_enabled() && oma_ts_pending_kind()==OMA_TS_PENDING_FOREGROUND;++i)
        oma_ts_key(1,OMA_TS_KEY_ESCAPE,0);
}
