#include "colourpipeline.h"
#include "graphicsruntime.h"
#include "previewrenderer.h"
#include "srgbbytevalues.h"
#include "appresources.h"
#include "../core/api/bridge.h"
#include "../core/openwork.h"
#include <OpenColorIO/OpenColorIO.h>
#include <QSettings>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QColorSpace>
#include <QTemporaryFile>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QDateTime>
#include <QElapsedTimer>
#include <QUrl>
#include <QCryptographicHash>
#include <lcms2.h>
#include <thread>
#include <OpenEXR/ImfInputFile.h>
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfStringAttribute.h>
#include <OpenEXR/ImfFloatAttribute.h>
#include <OpenEXR/ImfIO.h>
#include <OpenEXR/ImfChromaticitiesAttribute.h>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <vector>
#include <stdexcept>

namespace OCIO = OCIO_NAMESPACE;
ColourPipeline *ColourPipeline::s_instance = nullptr;

struct ColourPipeline::State {
    OCIO::ConstConfigRcPtr config;
    OCIO::ConstCPUProcessorRcPtr processor, srgb, srgbInput;
    OCIO::ConstProcessorRcPtr viewingProcessor;
    QString path, display, view;
    double exposure = 0;
    // Rebuilt whenever the proof settings change. The display uses the table;
    // the Little CMS transform it was baked from stays as its reference.
    cmsHTRANSFORM proof = nullptr;
    OmaPreview::ProofLut proofLut;
    ~State() { if(proof) cmsDeleteTransform(proof); }
};

namespace {
const QString bundledConfigId=QStringLiteral("oma://colour/1");
QString settingsConfigPath(const QString &path) {
    const QString canonical=QFileInfo(path).canonicalFilePath();
    return !canonical.isEmpty() && canonical==QFileInfo(ColourPipeline::defaultConfigPath()).canonicalFilePath() ? bundledConfigId : path;
}
OCIO::ConstProcessorRcPtr spaceProcessor(const OCIO::ConstConfigRcPtr &active,const QString &name,bool output);
QStringList fileSpaceNames(const OCIO::ConstConfigRcPtr &config) {
    QStringList names={"Oma / sRGB","Oma / Display P3","Oma / Linear Rec.709"};
    for(int i=0;i<config->getNumColorSpaces();++i) {
        const auto *name=config->getColorSpaceNameByIndex(i);
        if (!config->getColorSpace(name)->isData()) names<<"Config / "+QString::fromUtf8(name);
    }
    return names;
}
OCIO::ConstConfigRcPtr readConfig(const QString &path) {
    const QString resolved=path==bundledConfigId ? ColourPipeline::defaultConfigPath() : path;
    const auto c = resolved.startsWith("ocio://")
        ? OCIO::Config::CreateFromBuiltinConfig(resolved.mid(7).toUtf8().constData())
        : OCIO::Config::CreateFromFile(resolved.toUtf8().constData());
    c->validate();
    return c;
}
QStringList displayNames(const OCIO::ConstConfigRcPtr &c) {
    QStringList out;
    for (int i = 0; i < c->getNumDisplays(); ++i) out << QString::fromUtf8(c->getDisplay(i));
    return out;
}
QStringList viewNames(const OCIO::ConstConfigRcPtr &c, const QString &d) {
    QStringList out;
    for (int i = 0; i < c->getNumViews(d.toUtf8().constData()); ++i)
        out << QString::fromUtf8(c->getView(d.toUtf8().constData(), i));
    return out;
}
int byte(float v) { return OmaPreview::byte(v); } // one rounding for both paths
bool validSize(int w, int h) { return w > 0 && h > 0 && qint64(w) * h <= 268435456; }
}

QString ColourPipeline::defaultConfigPath() { return omaResourcePath("colour/oma-v1/config.ocio",QStringLiteral(OMAIMAGE_COLOUR_CONFIG)); }
static void installFilePipeline(ColourPipeline *pipeline);
ColourPipeline::ColourPipeline(QObject *parent) : QObject(parent) {
    s_instance = this; installFilePipeline(this);
    if(auto *graphics=GraphicsRuntime::instance()) {
        connect(graphics,&GraphicsRuntime::preferenceChanged,this,&ColourPipeline::changed);
        // Refresh once per view when GPU processing becomes available. Edge tiles can
        // finish calibration at different times.
        connect(graphics,&GraphicsRuntime::previewReady,this,[this](const QString &id) {
            if(!m_state || id!=QString::fromUtf8(m_state->viewingProcessor->getCacheID()))return;
            if(m_gpuRefreshed==id)return;
            m_gpuRefreshed=id;
            emit changed();
        });
    }
}
ColourPipeline::~ColourPipeline() { if (s_instance == this) { oma_colour_set_native_preview_policy(nullptr); oma_colour_set_input_name(nullptr); oma_colour_set_pipeline(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr); s_instance = nullptr; } }
ColourPipeline *ColourPipeline::instance() { return s_instance; }
QString ColourPipeline::configPath() const { return m_state ? m_state->path : QString(); }
QString ColourPipeline::configName() const { return m_state ? QString::fromUtf8(m_state->config->getName()) : QString(); }
QString ColourPipeline::configId() const { return m_state ? QString::fromUtf8(m_state->config->getCacheID()) : QString(); }
QString ColourPipeline::display() const { return m_state ? m_state->display : QString(); }
QString ColourPipeline::view() const { return m_state ? m_state->view : QString(); }
double ColourPipeline::exposure() const { return m_state ? m_state->exposure : 0; }
QStringList ColourPipeline::displays() const { return m_state ? displayNames(m_state->config) : QStringList(); }
QStringList ColourPipeline::views() const { return m_state ? viewNames(m_state->config, display()) : QStringList(); }

bool ColourPipeline::loadSettings() {
    QSettings s;
    m_inputSpace=s.value("colour/input",m_inputSpace).toString();
    m_outputSpace=s.value("colour/output",m_outputSpace).toString();
    // An unset application preference inherits the engine's existing input
    // policy. A deliberately stored blank still clears that assumption.
    if(s.contains("colour/assumedCmykProfile"))
        oma_colour_set_assumed_cmyk_profile(s.value("colour/assumedCmykProfile").toString().toUtf8().constData());
    char *assumed=oma_colour_assumed_cmyk_profile();
    setProperty("omaAssumedCmykProfile",QString::fromUtf8(assumed ? assumed : ""));
    oma_free(assumed);
    // Proof settings are restored before the first configure so the very
    // first render already carries them; rebuildProof needs a live state and
    // is called again at the end of configure().
    m_proofProfile=s.value("colour/proofProfile").toString();
    m_proofEnabled=s.value("colour/proofEnabled",false).toBool();
    m_gamutWarning=s.value("colour/gamutWarning",false).toBool();
    m_proofIntent=qBound(0,s.value("colour/proofIntent",0).toInt(),3);
    m_proofBlackPoint=s.value("colour/proofBlackPoint",true).toBool();
    if(!m_proofProfile.isEmpty()) {
        if(cmsHPROFILE probe=cmsOpenProfileFromFile(m_proofProfile.toUtf8().constData(),"r")) {
            char text[256]={};
            if(cmsGetProfileInfoASCII(probe,cmsInfoDescription,"en","US",text,sizeof(text)-1))
                m_proofProfileName=QString::fromLatin1(text);
            cmsCloseProfile(probe);
        }
        if(m_proofProfileName.isEmpty())m_proofProfileName=QFileInfo(m_proofProfile).fileName();
    }
    const QString env = qEnvironmentVariable("OCIO");
    const QString path = env.isEmpty() ? s.value("colour/config", bundledConfigId).toString() : env;
    const bool same = path == s.value("colour/config").toString();
    if (!same) { m_inputSpace="Automatic (ICC)";m_outputSpace="Source profile"; }
    if (configure(path, same ? s.value("colour/display").toString() : QString(),
                  same ? s.value("colour/view").toString() : QString(),
                  same ? s.value("colour/exposure", 0).toDouble() : 0, false)) return true;
    const QString failure = m_error;
    m_inputSpace="Automatic (ICC)";m_outputSpace="Source profile";
    if (!configure(defaultConfigPath(), {}, {}, 0, false)) return false;
    m_error = tr("Using Oma Colour 1 because the requested configuration failed: %1").arg(failure);
    emit errorChanged();
    return true;
}

bool ColourPipeline::configure(const QString &requestedPath, const QString &requestedDisplay,
                               const QString &requestedView, double ev, bool persist,
                               const QString &requestedInput,const QString &requestedOutput) {
    try {
        if (!std::isfinite(ev) || ev < -20 || ev > 20) throw std::runtime_error("Exposure must be between -20 and 20 stops.");
        OCIO::ClearAllCaches(); // reload edited config/LUT files; active processors remain valid
        auto next = std::make_unique<State>();
        next->path = requestedPath.trimmed().isEmpty() ? defaultConfigPath() : requestedPath.trimmed();
        if(next->path==bundledConfigId)next->path=defaultConfigPath();
        if (!next->path.startsWith("ocio://")) next->path = QFileInfo(next->path).absoluteFilePath();
        next->config = readConfig(next->path);
        next->display = requestedDisplay.isEmpty() ? QString::fromUtf8(next->config->getDefaultDisplay()) : requestedDisplay;
        if (!displayNames(next->config).contains(next->display)) throw std::runtime_error("The selected display is not in this configuration.");
        next->view = requestedView.isEmpty() ? QString::fromUtf8(next->config->getDefaultView(next->display.toUtf8().constData())) : requestedView;
        if (!viewNames(next->config, next->display).contains(next->view)) throw std::runtime_error("The selected view is not in this configuration.");
        auto group = OCIO::GroupTransform::Create();
        auto matrix = OCIO::MatrixTransform::Create();
        const double gain = std::exp2(ev);
        const double diagonal[] = {gain,0,0,0, 0,gain,0,0, 0,0,gain,0, 0,0,0,1};
        matrix->setMatrix(diagonal);
        group->appendTransform(matrix);
        const auto base = readConfig(defaultConfigPath());
        const char *inputRole;
        if (next->config->hasRole("oma_interchange")) inputRole = "oma_interchange";
        else if (next->config->hasRole(OCIO::ROLE_INTERCHANGE_SCENE)) {
            // Both configs explicitly define the standard ACES2065-1 interchange.
            group->appendTransform(base->getProcessor("oma_interchange", OCIO::ROLE_INTERCHANGE_SCENE)->createGroupTransform());
            inputRole = OCIO::ROLE_INTERCHANGE_SCENE;
        } else throw std::runtime_error("Configuration needs oma_interchange (linear Rec.709 D65) or aces_interchange (ACES2065-1).");
        auto displayTransform = OCIO::DisplayViewTransform::Create();
        displayTransform->setSrc(inputRole);
        displayTransform->setDisplay(next->display.toUtf8().constData());
        displayTransform->setView(next->view.toUtf8().constData());
        group->appendTransform(displayTransform);
        next->viewingProcessor = next->config->getProcessor(group);
        next->processor = next->viewingProcessor->getDefaultCPUProcessor();
        next->srgb = base->getProcessor("oma_interchange", "sRGB")->getDefaultCPUProcessor();
        next->srgbInput = base->getProcessor("sRGB", "oma_interchange")->getDefaultCPUProcessor();
        next->exposure = ev;
        const QString input=requestedInput.isEmpty() ? m_inputSpace : requestedInput;
        const QString output=requestedOutput.isEmpty() ? m_outputSpace : requestedOutput;
        if (input!="Automatic (ICC)") spaceProcessor(next->config,input,false);
        if (output!="Source profile") spaceProcessor(next->config,output,true);
        m_state = std::move(next);
        if(auto *graphics=GraphicsRuntime::instance()) {
            graphics->setPreviewProcessor(QString::fromUtf8(m_state->viewingProcessor->getCacheID()));
            primeGpu(); // measure the new view before a document asks for it
        }
        rebuildProof(); // the previous state owned the old transform
        m_inputSpace=input;m_outputSpace=output;
        m_error.clear();
        ++m_revision;
        if (persist) {
            QSettings s;
            s.setValue("colour/config", settingsConfigPath(configPath()));
            s.setValue("colour/display", display());
            s.setValue("colour/view", view());
            s.setValue("colour/exposure", exposure());
            s.setValue("colour/input",input);s.setValue("colour/output",output);
        }
        emit changed(); emit errorChanged(); emit fileSpacesChanged();
        return true;
    } catch (const std::exception &e) {
        m_error = QString::fromUtf8(e.what());
        emit errorChanged();
        return false;
    }
}

bool ColourPipeline::configureWithCmyk(const QString &path,const QString &display,const QString &view,
                                       double exposure,bool persist,const QString &input,const QString &output,
                                       const QString &assumedCmykProfile) {
    const QString assumed=assumedCmykProfile.trimmed().isEmpty() ? QString() :
        QFileInfo(assumedCmykProfile.trimmed()).absoluteFilePath();
    if(!assumed.isEmpty()) {
        cmsHPROFILE profile=cmsOpenProfileFromFile(assumed.toUtf8().constData(),"r");
        const bool valid=profile && cmsGetColorSpace(profile)==cmsSigCmykData &&
            cmsIsIntentSupported(profile,INTENT_RELATIVE_COLORIMETRIC,LCMS_USED_AS_INPUT) &&
            cmsIsIntentSupported(profile,INTENT_RELATIVE_COLORIMETRIC,LCMS_USED_AS_OUTPUT);
        if(profile)cmsCloseProfile(profile);
        if(!valid) {m_error=tr("Choose a readable CMYK ICC profile for untagged imports.");emit errorChanged();return false;}
    }
    if(!configure(path,display,view,exposure,persist,input,output))return false;
    oma_colour_set_assumed_cmyk_profile(assumed.toUtf8().constData());
    setProperty("omaAssumedCmykProfile",assumed);
    if(persist) {QSettings settings;settings.setValue("colour/assumedCmykProfile",assumed);}
    emit fileSpacesChanged();return true;
}

QVariantMap ColourPipeline::inspect(const QString &path, const QString &d) {
    try {
        auto c = readConfig(path.trimmed().isEmpty() ? defaultConfigPath() : path.trimmed());
        const QString display = d.isEmpty() ? QString::fromUtf8(c->getDefaultDisplay()) : d;
        return {{"name", QString::fromUtf8(c->getName())}, {"displays", displayNames(c)}, {"fileSpaces",fileSpaceNames(c)},
                {"display", display}, {"views", viewNames(c, display)},
                {"view", QString::fromUtf8(c->getDefaultView(display.toUtf8().constData()))}};
    } catch (const std::exception &e) { return {{"error", QString::fromUtf8(e.what())}}; }
}

namespace {
// Plain counters on the GUI thread's display path; the preview worker only
// reports through the decision values already returned to render().
ColourPipeline::Stats g_stats;
}
void ColourPipeline::resetStats() { g_stats=Stats{}; }
ColourPipeline::Stats ColourPipeline::stats() { return g_stats; }

// Measure the view before a document needs it. A calibration takes about
// two seconds on the worker, and a whole-image render that starts before it
// lands pays the CPU price for roughly half its tiles — so the moment to
// start is when the view is chosen, not when the first tile arrives. The
// tile is synthetic: a display conversion is pointwise, so its cost and its
// parity depend on the values, not on which picture they came from, and a
// spread that runs past 1.0 exercises the shoulder a photograph might not.
void ColourPipeline::primeGpu() const {
    auto *graphics=GraphicsRuntime::instance();
    if(!graphics || !m_state || graphics->preference()=="cpu")return;
    constexpr int tile=1024;
    std::vector<float> probe(size_t(tile)*tile*4);
    for(int y=0;y<tile;++y)for(int x=0;x<tile;++x) {
        float *p=probe.data()+(size_t(y)*tile+x)*4;
        const float u=x/float(tile-1),v=y/float(tile-1);
        p[0]=u*u*4.f; p[1]=v*v*4.f; p[2]=(1.f-u)*(1.f-u)*4.f; p[3]=1.f;
    }
    graphics->warmPreview({{probe.data(),tile,tile,tile*4},m_state->viewingProcessor,m_state->processor});
}

QImage ColourPipeline::render(float *rgba, int w, int h, int mode) const {
    if (!m_state || !rgba || !validSize(w,h)) return {};
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    if (out.isNull()) return {};
    renderInto(rgba, w, h, mode, out, {});
    return out;
}

void ColourPipeline::renderInto(float *rgba, int w, int h, int mode, QImage &out, QPoint destination) const {
    QElapsedTimer renderTimer; renderTimer.start();
    ++g_stats.renderCalls; g_stats.renderPixels+=long(w)*h;
    const bool trace=qint64(w)*h>=4000000 && qEnvironmentVariableIsSet("OMA_GPU_TRACE");
    if(trace)qInfo("colour: %lld render %dx%d begins",QDateTime::currentMSecsSinceEpoch()%100000,w,h);
    // Diagnostic modes reproduce the reference view exactly and never proof.
    const OmaPreview::Proof proof{mode==0 && m_state->proof ? &m_state->proofLut : nullptr};
    auto *graphics=GraphicsRuntime::instance();
    if(graphics && mode!=-1 && (mode!=0 || graphics->preference()!="cpu") && qint64(w)*h>=65536) {
        constexpr int tile=1024;
        OmaPreview::Scratch scratch;
        // Pad the edge tiles so the GPU can use one calibrated tile size throughout the
        // image.
        std::vector<float> padIn,padOut;
        qint64 packNanos=0;
        const QString id=QString::fromUtf8(m_state->viewingProcessor->getCacheID());
        for(int y0=0;y0<h;y0+=tile)for(int x0=0;x0<w;x0+=tile) {
            const int tw=qMin(tile,w-x0),th=qMin(tile,h-y0);
            const bool whole=tw==tile && th==tile;
            const bool pad=!whole && qint64(tw)*th>=qint64(tile)*tile/4;
            const int askw=whole||pad ? tile : tw,askh=whole||pad ? tile : th;
            const OmaPreview::View source{rgba+(size_t(y0)*w+x0)*4,tw,th,w*4};
            const int decision=qint64(tw)*th<65536 ? 1 : mode==0 ? graphics->previewDecision(&m_state->viewingProcessor,id,askw,askh) : 2;
            // Any tile may be offered: the application calibrates a processor
            // once, whatever the tile size, and a later offer only hands the
            // shared library a size it has not admitted yet.
            if(decision==0)
                graphics->warmPreview({source,m_state->viewingProcessor,m_state->processor,askw,askh});
            bool rendered=false;
            if(decision==0)++g_stats.warmTiles;
            if(decision==2 && !proof.active())try {
                // The usual path: the engine packs the display bytes and the
                // download is a quarter of a float tile. A proof needs the
                // float result (it transforms after the view), below.
                OmaGpuStats stats;
                std::vector<uint8_t> padBytes;
                rendered=OmaPreview::gpuPacked(source,scratch,[&](const float *input,uint8_t *bytes) {
                    if(!pad)return graphics->transformPacked(&m_state->viewingProcessor,input,tw,th,bytes,&stats,mode);
                    padIn.assign(size_t(tile)*tile*4,0.f);
                    padBytes.resize(size_t(tile)*tile*4);
                    for(int y=0;y<th;++y)std::memcpy(padIn.data()+size_t(y)*tile*4,input+size_t(y)*tw*4,size_t(tw)*16);
                    if(!graphics->transformPacked(&m_state->viewingProcessor,padIn.data(),tile,tile,padBytes.data(),&stats,mode))return false;
                    for(int y=0;y<th;++y)std::memcpy(bytes+size_t(y)*tw*4,padBytes.data()+size_t(y)*tile*4,size_t(tw)*4);
                    return true;
                },out,destination.x()+x0,destination.y()+y0,nullptr,&packNanos);
            } catch(const std::bad_alloc &) {}
            else if(decision==2)try {
                OmaGpuStats stats;
                rendered=OmaPreview::gpu(source,scratch,[&](const float *input,float *converted) {
                    if(!pad)return graphics->transform(&m_state->viewingProcessor,input,tw,th,converted,&stats,mode);
                    padIn.assign(size_t(tile)*tile*4,0.f);
                    padOut.resize(padIn.size());
                    for(int y=0;y<th;++y)std::memcpy(padIn.data()+size_t(y)*tile*4,input+size_t(y)*tw*4,size_t(tw)*16);
                    if(!graphics->transform(&m_state->viewingProcessor,padIn.data(),tile,tile,padOut.data(),&stats,mode))return false;
                    for(int y=0;y<th;++y)std::memcpy(converted+size_t(y)*tw*4,padOut.data()+size_t(y)*tile*4,size_t(tw)*16);
                    return true;
                },out,destination.x()+x0,destination.y()+y0,nullptr,&proof,&packNanos);
            } catch(const std::bad_alloc &) {}
            // Refused and pending jobs retain the original RGB row processor.
            if(decision==2 && !rendered)++g_stats.gpuRefused;
            if(!rendered)OmaPreview::cpu(source,m_state->processor,out,destination.x()+x0,destination.y()+y0,nullptr,&proof);
            rendered ? ++g_stats.gpuTiles : ++g_stats.cpuTiles;
        }
        g_stats.packMicros+=packNanos/1000;
    } else {
        OmaPreview::cpu({rgba,w,h,w*4},m_state->processor,out,destination.x(),destination.y(),nullptr,&proof);
        ++g_stats.cpuTiles;
    }
    g_stats.renderMicros+=renderTimer.nsecsElapsed()/1000;
    if(trace)qInfo("colour: %lld render ends",QDateTime::currentMSecsSinceEpoch()%100000);
}


QVariantMap ColourPipeline::previewCalibration(int w,int h) const {
    auto *graphics=GraphicsRuntime::instance();
    return m_state && graphics ? graphics->previewCalibration(QString::fromUtf8(m_state->viewingProcessor->getCacheID()),w,h) : QVariantMap{};
}

QStringList ColourPipeline::proofIntentNames() const {
    return {tr("Perceptual"),tr("Relative Colorimetric"),tr("Saturation"),tr("Absolute Colorimetric")};
}
void ColourPipeline::rebuildProof() {
    if(!m_state)return;
    if(m_state->proof) { cmsDeleteTransform(m_state->proof); m_state->proof=nullptr; }
    m_state->proofLut.nodes.clear();
    ++m_proofRevision;
    m_proofError.clear();
    if(!m_proofEnabled || m_proofProfile.isEmpty())return;
    cmsHPROFILE device=cmsOpenProfileFromFile(m_proofProfile.toUtf8().constData(),"r");
    if(!device) { m_proofError=tr("The proof profile could not be read."); return; }
    // The view transform has already produced display-encoded sRGB, so that
    // is the space the proof starts and ends in.
    cmsHPROFILE display=cmsCreate_sRGBProfile();
    static const cmsUInt32Number intents[]={INTENT_PERCEPTUAL,INTENT_RELATIVE_COLORIMETRIC,
                                            INTENT_SATURATION,INTENT_ABSOLUTE_COLORIMETRIC};
    const int index=qBound(0,m_proofIntent,3);
    // No one-pixel cache: it is the only state a transform mutates, and the
    // table below is baked from several threads at once.
    cmsUInt32Number flags=cmsFLAGS_SOFTPROOFING|cmsFLAGS_NOCACHE;
    if(m_proofBlackPoint)flags|=cmsFLAGS_BLACKPOINTCOMPENSATION;
    if(m_gamutWarning)flags|=cmsFLAGS_GAMUTCHECK;
    // the reference editor’s neutral grey, so a warning reads as "no information here"
    // rather than as image content.
    cmsUInt16Number alarm[cmsMAXCHANNELS]={0x8080,0x8080,0x8080};
    cmsSetAlarmCodes(alarm);
    m_state->proof=cmsCreateProofingTransform(display,TYPE_RGB_FLT,display,TYPE_RGB_FLT,device,
                                              intents[index],INTENT_RELATIVE_COLORIMETRIC,flags);
    // The colours come from a transform without the gamut check, so the alarm
    // grey never enters the table as a colour to interpolate towards; where
    // the checked transform answers differently, the device cannot reach it.
    cmsHTRANSFORM clean=m_gamutWarning && m_state->proof
        ? cmsCreateProofingTransform(display,TYPE_RGB_FLT,display,TYPE_RGB_FLT,device,intents[index],
                                     INTENT_RELATIVE_COLORIMETRIC,flags&~cmsUInt32Number(cmsFLAGS_GAMUTCHECK))
        : nullptr;
    if(display)cmsCloseProfile(display);
    cmsCloseProfile(device);
    if(!m_state->proof || (m_gamutWarning && !clean)) {
        if(clean)cmsDeleteTransform(clean);
        if(m_state->proof) { cmsDeleteTransform(m_state->proof); m_state->proof=nullptr; }
        m_proofError=tr("A proof could not be built from that profile.");return;
    }
    constexpr int N=OmaPreview::ProofLut::N;
    auto &lut=m_state->proofLut;
    lut.warn=m_gamutWarning;
    for(int c=0;c<3;++c)lut.alarm[c]=alarm[c]/65535.f;
    lut.nodes.resize(size_t(N)*N*N*4);
    // The blue slices are independent and can be distributed across threads.
    const auto slices=[&](int first,int last) {
    std::vector<float> grid(size_t(N)*N*3),checked(grid.size()),plain(grid.size());
    for(int b=first;b<last;++b) {
        for(int g=0;g<N;++g)for(int r=0;r<N;++r) {
            float *p=grid.data()+(size_t(g)*N+r)*3;
            p[0]=r/float(N-1);p[1]=g/float(N-1);p[2]=b/float(N-1);
        }
        cmsDoTransform(m_state->proof,grid.data(),checked.data(),cmsUInt32Number(N*N));
        if(clean)cmsDoTransform(clean,grid.data(),plain.data(),cmsUInt32Number(N*N));
        const float *colour=clean ? plain.data() : checked.data();
        for(int i=0;i<N*N;++i) {
            float *node=lut.nodes.data()+(size_t(b)*N*N+i)*4;
            bool outside=false;
            for(int c=0;c<3;++c) {
                node[c]=colour[i*3+c];
                outside|=clean && std::abs(checked[i*3+c]-plain[i*3+c])>1e-4f;
            }
            node[3]=outside ? 1.f : 0.f;
        }
    }
    };
    const int workers=int(std::clamp(std::thread::hardware_concurrency(),1u,16u));
    const int step=(N+workers-1)/workers;
    std::vector<std::thread> pool;
    try {
        for(int first=step;first<N;first+=step)pool.emplace_back(slices,first,std::min(N,first+step));
        slices(0,std::min(N,step));
        for(auto &t:pool)t.join();
    } catch(const std::system_error &) {
        for(auto &t:pool)if(t.joinable())t.join();
        slices(0,N);
    }
    if(clean)cmsDeleteTransform(clean);
}
// How far the table is from the transform it was baked from, over seeded
// colours: the largest and mean difference in display units among colours
// both agree are reachable, and the share where they disagree about that.
QVariantMap ColourPipeline::proofAccuracy(int samples) const {
    if(!m_state || !m_state->proof || m_state->proofLut.nodes.empty() || samples<1)return {};
    std::vector<float> in(size_t(samples)*3),reference(in.size()),table;
    quint32 seed=0x6f6d61;
    for(auto &v:in) { seed=seed*1664525u+1013904223u; v=float(seed>>8)/float(1u<<24); }
    table=in;
    cmsDoTransform(m_state->proof,in.data(),reference.data(),cmsUInt32Number(samples));
    m_state->proofLut.apply(table.data(),samples);
    const auto &lut=m_state->proofLut;
    double worst=0,sum=0;int compared=0,disagree=0;
    for(int i=0;i<samples;++i) {
        const auto alarmed=[&](const float *p) {
            return lut.warn && std::abs(p[0]-lut.alarm[0])<1e-4f && std::abs(p[1]-lut.alarm[1])<1e-4f && std::abs(p[2]-lut.alarm[2])<1e-4f;
        };
        const bool a=alarmed(reference.data()+i*3),b=alarmed(table.data()+i*3);
        if(a!=b) { ++disagree;continue; }
        if(a)continue;
        for(int c=0;c<3;++c) { const double d=std::abs(double(reference[i*3+c])-table[i*3+c]);worst=std::max(worst,d);sum+=d; }
        ++compared;
    }
    return {{"samples",samples},{"compared",compared},{"maximum",worst},{"mean",compared ? sum/(compared*3.0) : 0.0},
            {"gamutDisagreement",double(disagree)/samples}};
}
bool ColourPipeline::setProofProfile(const QString &path) {
    const QString resolved=path.startsWith("file://") ? QUrl(path).toLocalFile() : path;
    cmsHPROFILE probe=resolved.isEmpty() ? nullptr : cmsOpenProfileFromFile(resolved.toUtf8().constData(),"r");
    if(!resolved.isEmpty() && !probe) {
        m_proofError=tr("That file is not a readable ICC profile.");emit proofChanged();return false;
    }
    QString name;
    if(probe) {
        char text[256]={};
        if(cmsGetProfileInfoASCII(probe,cmsInfoDescription,"en","US",text,sizeof(text)-1))name=QString::fromLatin1(text);
        cmsCloseProfile(probe);
    }
    m_proofProfile=resolved;
    m_proofProfileName=name.isEmpty() ? QFileInfo(resolved).fileName() : name;
    QSettings s;s.setValue("colour/proofProfile",m_proofProfile);
    rebuildProof();++m_revision;emit proofChanged();emit changed();return m_proofError.isEmpty();
}
void ColourPipeline::setProofEnabled(bool on) {
    if(m_proofEnabled==on)return;
    m_proofEnabled=on;QSettings().setValue("colour/proofEnabled",on);
    rebuildProof();++m_revision;emit proofChanged();emit changed();
}
void ColourPipeline::setGamutWarning(bool on) {
    if(m_gamutWarning==on)return;
    m_gamutWarning=on;QSettings().setValue("colour/gamutWarning",on);
    rebuildProof();++m_revision;emit proofChanged();emit changed();
}
void ColourPipeline::setProofIntent(int intent) {
    const int clamped=qBound(0,intent,3);
    if(m_proofIntent==clamped)return;
    m_proofIntent=clamped;QSettings().setValue("colour/proofIntent",clamped);
    rebuildProof();++m_revision;emit proofChanged();emit changed();
}
void ColourPipeline::setProofBlackPoint(bool on) {
    if(m_proofBlackPoint==on)return;
    m_proofBlackPoint=on;QSettings().setValue("colour/proofBlackPoint",on);
    rebuildProof();++m_revision;emit proofChanged();emit changed();
}

QImage ColourPipeline::readRegion(int x,int y,int w,int h) const {
    if (!validSize(w,h)) return {};
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    if (out.isNull()) return {};
    // The preview only keeps 4 bytes per pixel. Bound the intermediate
    // 16-byte linear data to 64 MiB, aligned to the 1024px GPU jobs. Only
    // publish this frame when all reads, including swapped tiles, succeeded.
    constexpr int maxPixels = 4 * 1024 * 1024;
    const bool single = qint64(w) * h <= maxPixels;
    const int cols = single ? w : qMin(w, 4096);
    const int rows = single ? h : qMin(h, maxPixels / cols / 1024 * 1024);
    for (int top = 0; top < h; top += rows)
        for (int left = 0; left < w; left += cols) {
            const QRect part(x + left, y + top, qMin(cols, w - left), qMin(rows, h - top));
            if (!readRegionInto(part, out, {left, top})) return {};
            if (!single) oma::core::OpenWork::displayStep();
        }
    return out;
}

bool ColourPipeline::readRegionInto(const QRect &region, QImage &out, QPoint destination) const {
    const int x = region.x(), y = region.y(), w = region.width(), h = region.height();
    if (!validSize(w, h)) return false;
    std::vector<float> pixels(size_t(w)*h*4);
    ++g_stats.readCalls;
    QElapsedTimer readTimer; readTimer.start();
    const int failed=oma_doc_read_linear(x,y,w,h,pixels.data());
    g_stats.readMicros+=readTimer.nsecsElapsed()/1000;
    // OMA_READ_TRACE=1: every composite read, its rect and what it cost --
    // how a slow edit is found to be one slow render or a hundred small ones.
    static const bool readTrace=qEnvironmentVariableIsSet("OMA_READ_TRACE");
    if(readTrace)fprintf(stderr,"read: %d,%d %dx%d %.1f ms\n",x,y,w,h,readTimer.nsecsElapsed()/1e6);
    // Reading can flush the engine and notify the canvas. Check its current
    // backing after the read and detach any images retained by other views.
    if (failed || !m_state || out.format() != QImage::Format_ARGB32_Premultiplied ||
        destination.x() < 0 || destination.y() < 0 || destination.x() > out.width() - w ||
        destination.y() > out.height() - h || !out.bits()) return false;
    renderInto(pixels.data(), w, h, 0, out, destination);
    return true;
}
const void *ColourPipeline::canvasProcessor() const {
    return m_state ? &m_state->viewingProcessor : nullptr;
}
bool ColourPipeline::canvasProof(const float **nodes,int *edge,float alarm[3],bool *warn,quint64 *revision) const {
    if(!m_state || !m_state->proof || m_state->proofLut.nodes.empty())return false;
    const auto &lut=m_state->proofLut;
    *nodes=lut.nodes.data();*edge=OmaPreview::ProofLut::N;*warn=lut.warn;*revision=m_proofRevision;
    for(int c=0;c<3;++c)alarm[c]=lut.alarm[c];
    return true;
}
QImage ColourPipeline::readLinearRegion(const QRect &region) const {
    if(!validSize(region.width(),region.height()))return {};
    QImage pixels(region.size(),QImage::Format_RGBA32FPx4);
    if(pixels.isNull())return {};
    QElapsedTimer timer;timer.start();++g_stats.readCalls;
    const int rc=oma_doc_read_linear(region.x(),region.y(),region.width(),region.height(),reinterpret_cast<float *>(pixels.bits()));
    g_stats.readMicros+=timer.nsecsElapsed()/1000;
    return rc ? QImage{} : pixels;
}
QImage ColourPipeline::documentThumbnail(int w,int h) const {
    if(w<1 || h<1 || w>4096 || h>4096)return {};
    std::vector<float> pixels(size_t(w)*h*4);
    int tw=0,th=0;
    if(oma_doc_thumbnail_linear(w,h,pixels.data(),&tw,&th))return {};
    return render(pixels.data(),tw,th,-1);
}
QImage ColourPipeline::layerThumbnail(int id,int w,int h) const {
    std::vector<float> pixels(size_t(w)*h*4);
    int tw=0,th=0;
    if (oma_layer_thumbnail_linear(id,w,h,pixels.data(),&tw,&th)) return {};
    return render(pixels.data(),tw,th);
}
QImage ColourPipeline::resourceThumbnail(int kind,int index,int w,int h) const {
    std::vector<float> pixels(size_t(w)*h*4);
    int tw=0,th=0;
    if (oma_res_thumbnail_linear(kind,index,w,h,pixels.data(),&tw,&th)) return {};
    return render(pixels.data(),tw,th);
}
QImage ColourPipeline::gradientPreview(void *editor,int w,int h) const {
    std::vector<float> pixels(size_t(w)*h*4);
    if (oma_gradient_editor_preview_linear(static_cast<OmaGradientEditor *>(editor),w,h,pixels.data())) return {};
    return render(pixels.data(),w,h);
}
QColor ColourPipeline::swatch(const QColor &c) const {
    if (!c.isValid()) return c;
    auto linear=[](double v) { return float(v <= .04045 ? v/12.92 : std::pow((v+.055)/1.055,2.4)); };
    float rgba[]={linear(c.redF()),linear(c.greenF()),linear(c.blueF()),float(c.alphaF())};
    const QImage preview=render(rgba,1,1);
    return preview.isNull() ? c : preview.pixelColor(0,0);
}
void ColourPipeline::encodeSrgb(float *rgba,int w,int h) const {
    if (!m_state || !validSize(w,h)) return;
    OCIO::PackedImageDesc desc(rgba,w,h,4);
    m_state->srgb->apply(desc);
}
QImage ColourPipeline::resizeSrgbTile(const QImage &source,int w,int h,bool wrap) const {
    if (!m_state || source.isNull() || !validSize(w,h)) return {};
    const QImage src=source.convertToFormat(QImage::Format_RGBA8888);
    QImage out(w,h,QImage::Format_RGBA8888);
    if (out.isNull()) return {};
    const int sw=src.width(),sh=src.height();
    std::vector<float> rows[2]={std::vector<float>(size_t(sw)*4),std::vector<float>(size_t(sw)*4)};
    std::vector<float> result(size_t(w)*4);
    int cached[2]={-1,-1};
    auto row=[&](int slot,int y) {
        if (cached[slot]==y) return;
        auto &data=rows[slot];const auto *p=src.constScanLine(y);
        for(int i=0;i<sw*4;++i)data[i]=p[i]/255.f;
        OCIO::PackedImageDesc desc(data.data(),sw,1,4);m_state->srgbInput->apply(desc);
        for(int x=0;x<sw;++x)for(int c=0;c<3;++c)data[x*4+c]*=data[x*4+3];
        cached[slot]=y;
    };
    for(int y=0;y<h;++y) {
        const double py=(y+.5)*sh/h-.5;const int iy=std::floor(py);const double fy=py-iy;
        row(0,wrap ? (iy+sh)%sh : std::clamp(iy,0,sh-1));
        row(1,wrap ? (iy+1+sh)%sh : std::clamp(iy+1,0,sh-1));
        for(int x=0;x<w;++x) {
            const double px=(x+.5)*sw/w-.5;const int ix=std::floor(px);const double fx=px-ix;
            const int x0=wrap ? (ix+sw)%sw : std::clamp(ix,0,sw-1);
            const int x1=wrap ? (ix+1+sw)%sw : std::clamp(ix+1,0,sw-1);
            for(int c=0;c<4;++c) result[x*4+c]=
                (1-fy)*((1-fx)*rows[0][x0*4+c]+fx*rows[0][x1*4+c])+
                   fy*((1-fx)*rows[1][x0*4+c]+fx*rows[1][x1*4+c]);
            for(int c=0;c<3;++c)result[x*4+c]=result[x*4+3]>0 ? result[x*4+c]/result[x*4+3] : 0;
        }
        encodeSrgb(result.data(),w,1);
        auto *dest=out.scanLine(y);
        for(int i=0;i<w*4;++i)dest[i]=byte(result[i]);
    }
    return out;
}

QString ColourPipeline::metadata() const {
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"schema","org.oma.colour/1"},
        {"config",configPath()},{"configName",configName()},{"configId",configId()},
        {"display",display()},{"view",view()},{"exposure",exposure()},
        {"interchange","linear Rec.709 D65"},{"workingSpace","Linear Rec.709"},{"precision","float32"},
        {"input",inputSpace()},{"output",outputSpace()},{"viewBaked",false}}).toJson(QJsonDocument::Compact));
}
QString ColourPipeline::documentProfile() const { return QString::fromUtf8(oma_doc_profile_name()); }

#include "colourfiles.inc"
