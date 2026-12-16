#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

namespace {
const QRegularExpression resourceSnapshotName(QStringLiteral("^resource-[0-9a-f-]{36}\\.(vbr|gbr|gih|ggr|pat|rgba)$"));
struct DraftFiles {
    QString directory,error;
    QStringList files;
    bool keep=false;
    explicit DraftFiles(const QString &folder):directory(folder) {
        const QFileInfo info(folder);
        if(!info.isAbsolute() || !info.isDir() || info.isSymLink())error=QStringLiteral("A private recovery directory is required.");
    }
    ~DraftFiles() {if(!keep)for(const auto &name:files)QFile::remove(directory+"/"+name);}
    QString name(const QString &extension) const {return "resource-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+extension;}
    template<class Save> QString native(const QString &extension,Save save) {
        if(!error.isEmpty())return {};
        const QString file=name(extension);char message[2048]={};
        if(save((directory+"/"+file).toUtf8().constData(),message,sizeof(message))) {
            error=QString::fromUtf8(message);if(error.isEmpty())error=QStringLiteral("The resource draft could not be written.");return {};
        }
        files<<file;return file;
    }
    QJsonObject image(const QImage &source) {
        if(source.isNull() || !error.isEmpty())return {};
        // Raw rows keep exact hidden RGB and avoid PNG compression during an
        // idle checkpoint. The small colour-space tag is preserved separately.
        const QImage rgba=source.convertToFormat(QImage::Format_RGBA8888);
        if(rgba.isNull() || rgba.width()>10000 || rgba.height()>10000 || qint64(rgba.width())*rgba.height()>64000000) {
            error=QStringLiteral("This resource source image exceeds the recovery limits.");return {};
        }
        const QString file=name(".rgba");QFile output(directory+"/"+file);
        if(!output.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {error=output.errorString();return {};}
        files<<file;
        if(!output.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)) {error=output.errorString();return {};}
        for(int y=0;y<rgba.height();++y)if(output.write(reinterpret_cast<const char *>(rgba.constScanLine(y)),rgba.width()*4)!=rgba.width()*4) {
            error=output.errorString();return {};
        }
        if(!output.flush()) {error=output.errorString();return {};}
        const auto profile=source.colorSpace().isValid() ? source.colorSpace().iccProfile() : QByteArray{};
        if(profile.size()>1024*1024) {error=QStringLiteral("This resource colour profile exceeds the recovery limits.");return {};}
        return {{"file",file},{"width",rgba.width()},{"height",rgba.height()},{"profile",QString::fromLatin1(profile.toBase64())}};
    }
};

QString draftFile(const QString &directory,const QJsonObject &state,const QString &name,QString &error) {
    const auto list=state["files"].toArray();bool listed=false;
    for(const auto &value:list)if(value.toString()==name)listed=true;
    const QFileInfo file(directory+"/"+name);
    if(!listed || !resourceSnapshotName.match(name).hasMatch() || !file.isFile() || file.isSymLink()) {
        error=QStringLiteral("A resource recovery file is missing or invalid.");return {};
    }
    return file.absoluteFilePath();
}
QImage draftImage(const QString &directory,const QJsonObject &state,const QJsonObject &image,QString &error) {
    if(image.isEmpty())return {};
    const int w=image["width"].toInt(),h=image["height"].toInt();
    if(w<1 || h<1 || w>10000 || h>10000 || qint64(w)*h>64000000) {
        error=QStringLiteral("A resource recovery image has invalid dimensions.");return {};
    }
    const auto path=draftFile(directory,state,image["file"].toString(),error);if(path.isEmpty())return {};
    QFile file(path);
    if(file.size()!=qint64(w)*h*4 || !file.open(QIODevice::ReadOnly)) {error=QStringLiteral("A resource recovery image is incomplete.");return {};}
    QImage pixels(w,h,QImage::Format_RGBA8888);
    if(pixels.isNull()) {error=QStringLiteral("Not enough memory to restore this resource source image.");return {};}
    for(int y=0;y<h;++y)if(file.read(reinterpret_cast<char *>(pixels.scanLine(y)),w*4)!=w*4) {
        error=QStringLiteral("A resource recovery image could not be read.");return {};
    }
    const auto encoded=image["profile"].toString().toLatin1();
    if(encoded.size()>1400000) {error=QStringLiteral("A resource colour profile exceeds the recovery limits.");return {};}
    if(!encoded.isEmpty()) {
        const auto profile=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
        const auto space=profile ? QColorSpace::fromIccProfile(profile.decoded) : QColorSpace{};
        if(!space.isValid()) {error=QStringLiteral("A resource colour profile is invalid.");return {};}
        pixels.setColorSpace(space);
    }
    return pixels;
}
}

QStringList ResourceModel::draftTypes() const {
    QStringList types;
    if(m_editor)types<<"generated";
    if(m_gradientEditor)types<<"gradient";
    if(m_patternDraft)types<<"pattern";
    if(m_pipeEditor)types<<"pipe";
    if(m_bitmapEditor)types<<"bitmap";
    return types;
}

QJsonObject ResourceModel::checkpointDraft(const QString &directory,QString &error) const {
    error.clear();if(!hasDraft())return {};
    DraftFiles output(directory);QJsonObject drafts;
    if(m_editor)drafts["generated"]=QJsonObject{{"native",output.native(".vbr",[&](const char *p,char *e,int n) {return oma_brush_editor_checkpoint(m_editor,p,e,n);})}};
    if(m_gradientEditor)drafts["gradient"]=QJsonObject{{"native",output.native(".ggr",[&](const char *p,char *e,int n) {return oma_gradient_editor_checkpoint(m_gradientEditor,p,e,n);})}};
    if(m_patternDraft)drafts["pattern"]=QJsonObject{
        {"native",output.native(".pat",[&](const char *p,char *e,int n) {return oma_pattern_draft_checkpoint(m_patternDraft,p,e,n);})},
        {"base",output.image(m_patternBase)},{"parameters",QJsonObject::fromVariantMap(patternDraft())}};
    if(m_pipeEditor)drafts["pipe"]=QJsonObject{
        {"native",output.native(".gih",[&](const char *p,char *e,int n) {return oma_brush_editor_checkpoint(m_pipeEditor,p,e,n);})},
        {"original",output.native(".gih",[&](const char *p,char *e,int n) {return oma_brush_editor_checkpoint(m_pipeOriginal,p,e,n);})}};
    if(m_bitmapEditor)drafts["bitmap"]=QJsonObject{
        {"native",output.native(".gbr",[&](const char *p,char *e,int n) {return oma_brush_editor_checkpoint(m_bitmapEditor,p,e,n);})},
        {"base",output.image(m_bitmapSource)},{"rendered",output.image(m_bitmapRendered)},
        {"parameters",QJsonObject::fromVariantMap(bitmapBrushDraft())},
        {"initialSpacing",m_bitmapInitialSpacing},{"frame",m_pipeFrameEditing}};
    if(!output.error.isEmpty()) {error=output.error;return {};}
    output.keep=true;
    return {{"version",1},{"kind",m_kind},{"drafts",drafts},{"files",QJsonArray::fromStringList(output.files)}};
}

bool ResourceModel::restoreDraft(const QJsonObject &state,const QString &directory,QString &error) {
    error.clear();if(state.isEmpty())return true;
    auto fail=[&](const QString &message) {error=message;return false;};
    if(hasDraft())return fail(tr("Save or cancel the open resource editor before restoring its draft."));
    if(state["version"].toInt()!=1 || state["kind"].toInt(-1)!=m_kind || !state["drafts"].isObject() ||
       !state["files"].isArray() || state["files"].toArray().size()>8)
        return fail(tr("The resource recovery state is invalid."));
    const auto drafts=state["drafts"].toObject();
    const auto generated=drafts["generated"].toObject(),gradient=drafts["gradient"].toObject(),
        pattern=drafts["pattern"].toObject(),bitmap=drafts["bitmap"].toObject(),pipe=drafts["pipe"].toObject();
    for(auto it=drafts.begin();it!=drafts.end();++it) {
        const bool valid=m_kind==0 ? (it.key()=="generated" || it.key()=="bitmap" || it.key()=="pipe")
                         : m_kind==1 ? it.key()=="pattern" : it.key()=="gradient";
        if(!valid || !it.value().isObject() || it.value().toObject().isEmpty())return fail(tr("The resource draft does not match this editor."));
    }
    if(drafts.isEmpty() || (!generated.isEmpty() && (!bitmap.isEmpty() || !pipe.isEmpty())))return fail(tr("The resource recovery editors are inconsistent."));
    QSet<QString> listed;
    for(const auto &value:state["files"].toArray()) {
        const auto name=value.toString();
        if(!value.isString() || listed.contains(name))return fail(tr("The resource recovery file list is invalid."));
        if(draftFile(directory,state,name,error).isEmpty())return false;
        listed.insert(name);
    }
    auto nativePath=[&](const QString &name,const QString &extension) {
        if(!name.endsWith(extension)) {error=tr("A resource snapshot has the wrong native format.");return QString{};}
        return draftFile(directory,state,name,error);
    };
    using BrushPtr=std::unique_ptr<OmaBrushEditor,decltype(&oma_brush_editor_free)>;
    using GradientPtr=std::unique_ptr<OmaGradientEditor,decltype(&oma_gradient_editor_free)>;
    using PatternPtr=std::unique_ptr<OmaPatternDraft,decltype(&oma_pattern_draft_free)>;
    auto brush=[&](const QJsonObject &item,const char *key,const char *extension) {
        BrushPtr result(nullptr,oma_brush_editor_free);if(item.isEmpty())return result;
        const auto path=nativePath(item[key].toString(),extension);if(path.isEmpty())return result;
        char message[2048]={};result.reset(oma_brush_editor_restore(path.toUtf8().constData(),message,sizeof(message)));
        if(!result)error=QString::fromUtf8(message);return result;
    };
    auto generatedDraft=brush(generated,"native",".vbr");
    auto bitmapDraft=brush(bitmap,"native",".gbr");
    auto pipeDraft=brush(pipe,"native",".gih");
    auto pipeOriginal=brush(pipe,"original",".gih");
    if((!generated.isEmpty() && !generatedDraft) || (!bitmap.isEmpty() && !bitmapDraft) ||
       (!pipe.isEmpty() && (!pipeDraft || !pipeOriginal)))return false;
    GradientPtr gradientDraft(nullptr,oma_gradient_editor_free);
    if(!gradient.isEmpty()) {
        const auto path=nativePath(gradient["native"].toString(),".ggr");if(path.isEmpty())return false;
        char message[2048]={};gradientDraft.reset(oma_gradient_editor_restore(path.toUtf8().constData(),message,sizeof(message)));
        if(!gradientDraft)return fail(QString::fromUtf8(message));
    }
    PatternPtr patternDraft(nullptr,oma_pattern_draft_free);
    const auto patternParameters=pattern["parameters"].toObject(),bitmapParameters=bitmap["parameters"].toObject();
    auto integer=[](const QJsonObject &object,const char *key,int low,int high) {
        const auto value=object[key];const double number=value.toDouble();
        return value.isDouble() && std::isfinite(number) && std::floor(number)==number && number>=low && number<=high;
    };
    for(const auto &parameters:{patternParameters,bitmapParameters})if(!parameters.isEmpty()) {
        if(!integer(parameters,"turns",0,3))return fail(tr("A resource recovery rotation is invalid."));
        for(const char *key:{"selection","editing","flipX","flipY","smooth"})if(!parameters[key].isBool())
            return fail(tr("A resource recovery option is invalid."));
    }
    if(!bitmap.isEmpty() && (!integer(bitmapParameters,"mode",0,1) || !bitmapParameters["color"].isBool() ||
       !bitmapParameters["pipeFrame"].isBool() || !bitmapParameters["hasInk"].isBool()))return fail(tr("The bitmap recovery mode is invalid."));
    const QImage patternBase=draftImage(directory,state,pattern["base"].toObject(),error);
    if(!error.isEmpty())return false;
    if(!pattern.isEmpty()) {
        if(patternBase.isNull())return fail(tr("The original pattern image is missing."));
        const auto path=nativePath(pattern["native"].toString(),".pat");if(path.isEmpty())return false;
        char message[2048]={};PatternPtr loaded(oma_pattern_draft_restore(path.toUtf8().constData(),message,sizeof(message)),oma_pattern_draft_free);
        if(!loaded)return fail(QString::fromUtf8(message));
        int w=0,h=0;std::unique_ptr<unsigned char,decltype(&std::free)> pixels(oma_pattern_draft_pixels(loaded.get(),&w,&h),&std::free);
        if(!pixels || patternParameters["width"].toInt()!=w || patternParameters["height"].toInt()!=h ||
           patternParameters["baseWidth"].toInt()!=patternBase.width() || patternParameters["baseHeight"].toInt()!=patternBase.height())
            return fail(tr("The pattern recovery dimensions do not match its pixels."));
        // Reconstruct the baseline first, then apply the saved current pixels.
        // Native Reset and the Qt transform controls must share the same base.
        patternDraft.reset(oma_pattern_draft_new(patternBase.constBits(),patternBase.width(),patternBase.height()));
        if(!patternDraft || oma_pattern_draft_replace(patternDraft.get(),pixels.get(),w,h))return fail(tr("The pattern reset state could not be restored."));
    }
    const QImage bitmapBase=draftImage(directory,state,bitmap["base"].toObject(),error);
    if(!error.isEmpty())return false;
    const QImage bitmapRendered=draftImage(directory,state,bitmap["rendered"].toObject(),error);
    if(!error.isEmpty())return false;
    const bool bitmapEditing=bitmapParameters["editing"].toBool(),forPipe=bitmapParameters["pipeFrame"].toBool();
    const int frame=bitmap["frame"].toInt(-1);
    if(!bitmap.isEmpty()) {
        int w=0,h=0,color=0,spacing=0;
        std::unique_ptr<unsigned char,decltype(&std::free)> pixels(oma_brush_editor_pixels(bitmapDraft.get(),&w,&h,&color,&spacing),&std::free);
        if(!pixels || bitmapBase.isNull() || bitmapBase.width()>4096 || bitmapBase.height()>4096 ||
           bitmapParameters["width"].toInt()!=w || bitmapParameters["height"].toInt()!=h ||
           bitmapParameters["baseWidth"].toInt()!=bitmapBase.width() || bitmapParameters["baseHeight"].toInt()!=bitmapBase.height() ||
           bitmapParameters["spacing"].toInt()!=spacing || bitmap["initialSpacing"].toInt()<1 || bitmap["initialSpacing"].toInt()>500 ||
           (bitmapEditing && (bitmapRendered.size()!=QSize(w,h) || bitmapParameters["color"].toBool()!=bool(color))) ||
           (forPipe && (!pipeDraft || frame< -1 || frame>=oma_brush_pipe_count(pipeDraft.get()))) || (!forPipe && pipeDraft))
            return fail(tr("The bitmap recovery controls do not match their brush data."));
        if(bitmapEditing) {
            const QRect crop(bitmapParameters["cropX"].toInt(),bitmapParameters["cropY"].toInt(),bitmapParameters["cropWidth"].toInt(),bitmapParameters["cropHeight"].toInt());
            if(crop.isEmpty() || !QRect(QPoint(0,0),bitmapBase.size()).contains(crop))return fail(tr("The bitmap recovery crop is outside its original image."));
        }
    }
    // No existing editor is touched until every native file, source image and
    // dependent reset state has been read successfully.
    m_editor=generatedDraft.release();m_gradientEditor=gradientDraft.release();m_patternDraft=patternDraft.release();
    m_bitmapEditor=bitmapDraft.release();m_pipeEditor=pipeDraft.release();m_pipeOriginal=pipeOriginal.release();
    m_draftCopy=true;m_pipeCopy=true;m_draftError.clear();
    if(m_patternDraft) {
        m_patternBase=patternBase;m_patternWidth=patternParameters["width"].toInt();m_patternHeight=patternParameters["height"].toInt();
        m_patternSelection=patternParameters["selection"].toBool();m_patternEditing=patternParameters["editing"].toBool();
        m_patternTurns=patternParameters["turns"].toInt();m_patternFlipX=patternParameters["flipX"].toBool();m_patternFlipY=patternParameters["flipY"].toBool();
        m_patternOffsetX=patternParameters["offsetX"].toInt();m_patternOffsetY=patternParameters["offsetY"].toInt();m_patternSmooth=patternParameters["smooth"].toBool();
    }
    if(m_bitmapEditor) {
        m_bitmapSource=bitmapBase;m_bitmapRendered=bitmapRendered;m_bitmapSourceKey=m_bitmapSource.cacheKey();
        m_bitmapEditing=bitmapEditing;m_bitmapColor=bitmapParameters["color"].toBool();m_bitmapForPipe=forPipe;m_pipeFrameEditing=frame;
        m_bitmapTurns=bitmapParameters["turns"].toInt();m_bitmapFlipX=bitmapParameters["flipX"].toBool();m_bitmapFlipY=bitmapParameters["flipY"].toBool();m_bitmapSmooth=bitmapParameters["smooth"].toBool();
        m_bitmapCrop=QRect(bitmapParameters["cropX"].toInt(),bitmapParameters["cropY"].toInt(),bitmapParameters["cropWidth"].toInt(),bitmapParameters["cropHeight"].toInt());
        m_bitmapMode=bitmapParameters["mode"].toInt();m_bitmapSpacing=bitmapParameters["spacing"].toInt();m_bitmapInitialSpacing=bitmap["initialSpacing"].toInt();
        m_bitmapSelection=bitmapParameters["selection"].toBool();m_bitmapHasInk=bitmapParameters["hasInk"].toBool();
    }
    if(m_pipeEditor)pipeChanged();else {++m_draftRevision;emit draftChanged();}
    // These names are safe defaults. The session's separate UI state restores
    // the user's actual text and active field after the dialogs are open.
    if(m_editor)emit brushEditorOpened(tr("Recovered Brush"));
    if(m_gradientEditor)emit gradientEditorOpened(tr("Recovered Gradient"));
    if(m_patternDraft)emit patternEditorOpened(tr("Recovered Pattern"));
    if(m_pipeEditor)emit pipeBrushEditorOpened(tr("Recovered Multi-tip Brush"));
    if(m_bitmapEditor)emit bitmapBrushEditorOpened(forPipe ? tr("Recovered Frame") : tr("Recovered Image Brush"));
    return true;
}
