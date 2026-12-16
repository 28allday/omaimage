#include "documentactions.h"
#include "documentpath.h"
#include "colourpipeline.h"
#include "../core/api/bridge.h"
#include "../core/openwork.h"
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QFileInfo>
#include <QDir>
#include <QStandardPaths>
#include <QSettings>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QBuffer>
#include <array>
#include <algorithm>
#include <cstdlib>
#include <future>

extern "C" unsigned oma_core_progress_begin(const char *text, int cancellable);
extern "C" void oma_core_progress_step(double fraction);
extern "C" void oma_core_open_published(unsigned token);
extern "C" void oma_core_progress_end(unsigned token);

namespace {
QSettings recentFileSettings() {
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                     QCoreApplication::organizationName(), QCoreApplication::applicationName()+"-recent-documents");
}

struct SaveTraceScope {
    uint64_t token;
    explicit SaveTraceScope(const char *stage,uint64_t bytes=0):token(oma_save_trace_begin(stage,bytes)) {}
    ~SaveTraceScope() {oma_save_trace_end(token,-1);}
};
}

DocumentActions::DocumentActions(std::function<QString(bool)> prepare,std::function<void()> refresh,QObject *parent)
    :QObject(parent),m_prepare(std::move(prepare)),m_refresh(std::move(refresh)) {
    auto recent = recentFileSettings();
    const auto stored = recent.contains("documents/recent")
        ? recent.value("documents/recent").toStringList() : QSettings().value("documents/recent").toStringList();
    for(const auto &path:stored)if(QFileInfo(path).isAbsolute() && !m_recent.contains(path) && m_recent.size()<20)m_recent<<path;
}
QVariantList DocumentActions::recentDocuments() const {
    QVariantList out;
    for(const auto &path:m_recent) {
        const QFileInfo file(path);
        out<<QVariantMap{{"url",QUrl::fromLocalFile(path)},{"name",file.fileName()},{"path",path},{"available",file.isFile()}};
    }
    return out;
}
void DocumentActions::remember(const QUrl &url) {
    if(!url.isLocalFile())return;
    const QFileInfo file(url.toLocalFile());if(!file.isFile())return;
    const QString path=file.canonicalFilePath();if(path.isEmpty())return;
    m_recent.removeAll(path);m_recent.prepend(path);
    while(m_recent.size()>20)m_recent.removeLast();
    persistRecent();
    emit recentChanged();
}
void DocumentActions::clearRecent() {
    m_recent.clear();
    persistRecent();
    m_recentWrites.finish();
    QSettings legacy;
    if (legacy.contains("documents/recent")) legacy.remove("documents/recent");
    emit recentChanged();
}
void DocumentActions::persistRecent() {
    m_recentWrites.submit([paths = m_recent] {
        // QML uses the main settings file on the GUI thread. Keep its lock
        // independent of the disk flush for newly opened documents.
        auto settings = recentFileSettings();
        settings.setValue("documents/recent", paths);
        settings.sync();
    });
}
bool DocumentActions::loadWithProgress(const QString &name, bool asLayers, const std::function<int()> &read, bool raw) {
    using oma::core::OpenWork;
    struct OpenCancelled {};
    const QString title = reverting() ? tr("Reloading %1").arg(name)
                        : asLayers ? tr("Opening %1 as layers").arg(name) : tr("Opening %1").arg(name);
    const auto stageName = [](OpenWork::Stage stage) {
        switch (stage) {
        case OpenWork::Reading: return tr("Reading image");
        case OpenWork::Layers: return tr("Reading layers");
        case OpenWork::Colour: return tr("Converting colours");
        case OpenWork::Developing: return tr("Developing camera RAW");
        case OpenWork::Preparing: return tr("Preparing pixels");
        case OpenWork::Composing: return tr("Compositing layers");
        case OpenWork::Display: return tr("Drawing canvas");
        }
        return QString();
    };
    QElapsedTimer elapsed;
    elapsed.start();
    // Keep the caller's synchronous success/failure contract. Decoder tasks
    // own no live tabs. Only this thread calls the progress handler, which
    // services the compositor and shields editing, recovery and shortcuts.
    OpenWork work(asLayers, [&](OpenWork::Stage stage, const OpenWork::Task &task) {
        const QString label = stageName(stage);
        const auto tick = [&] {
            const int seconds = int(elapsed.elapsed() / 1000);
            if (m_loadingStage != label || m_loadingSeconds != seconds) {
                m_loadingStage = label;
                m_loadingSeconds = seconds;
                emit loadingChanged();
            }
            oma_core_progress_step(-1);
        };
        tick();
        if (!task) return;
        if (oma_progress_cancelled()) throw OpenCancelled{};
        auto pending = std::async(std::launch::async, task);
        while (pending.wait_for(std::chrono::milliseconds(16)) != std::future_status::ready) tick();
        pending.get();
        // A codec may not be interruptible. Discard its private result at
        // this boundary, before any of it can reach a tab or undo history.
        if (oma_progress_cancelled()) throw OpenCancelled{};
    });
    // Install the open guard before the very first progress event can
    // dispatch a queued shortcut or another request to switch tabs.
    m_loadingStage = stageName(OpenWork::Reading);
    m_loadingSeconds = 0;
    emit loadingChanged();
    const unsigned token = oma_core_progress_begin(title.toUtf8().constData(), !raw && !reverting());
    const auto finish = qScopeGuard([&] {
        oma_core_progress_end(token);
        m_loadingStage.clear();
        m_loadingSeconds = 0;
        emit loadingChanged();
    });
    try {
        if (read()) {
            if (work.rasterTooLarge())
                m_error = tr("%1 exceeds the image limit of 100,000 pixels per side or 268,435,456 pixels in total.").arg(name);
            else m_error = tr("Could not open %1. Your documents have been kept.").arg(name);
            return false;
        }
    } catch (const OpenCancelled &) {
        emit openCancelled(name);
        return false;
    } catch (const std::bad_alloc &) {
        m_error = tr("There is not enough memory to open %1.").arg(name);
        return false;
    } catch (const std::exception &error) {
        m_error = tr("Could not open %1. %2").arg(name, QString::fromUtf8(error.what()));
        return false;
    }
    oma_core_open_published(token);
    OpenWork::displayStep();
    m_refresh();
    return true;
}
bool DocumentActions::developRaw(const QString &name, bool asLayer, const std::function<int()> &read) {
    if (active()) return false;
    m_operation = Loading;
    m_error.clear();
    emit changed();
    const bool ok = loadWithProgress(name, asLayer, read, true);
    m_operation = None;
    emit changed();
    return ok;
}
bool DocumentActions::load(const QUrl &url,bool asLayers) {
    if(active())return false;
    m_error=m_prepare(false);
    if(m_error.isEmpty() && (!url.isLocalFile() || (asLayers && !oma_doc_is_open())))
        m_error=tr("Choose a local image file and an open document for layer imports.");
    if(!m_error.isEmpty()) {emit changed();emit blocked(m_error);return false;}
    if(m_rawHandler && m_rawHandler(url,asLayers)) {remember(url);emit changed();return true;}
    m_operation=Loading;emit changed();
    const QFileInfo file(url.toLocalFile());
    const auto path=file.absoluteFilePath().toUtf8();
    const bool ok=loadWithProgress(file.fileName(),asLayers,[&] {
        return asLayers ? oma_doc_open_layers(path.constData()) : oma_doc_open(path.constData());
    });
    m_operation=None;
    if(ok)remember(url);
    emit changed();if(!ok && !m_error.isEmpty())emit blocked(m_error);
    return ok;
}
bool DocumentActions::openImage(const QUrl &url) {return load(url,false);}
bool DocumentActions::openAsLayers(const QUrl &url) {return load(url,true);}
QVariantMap DocumentActions::metadataInfo() const {
    QStringList fields;QVariantList tags;
    for(int i=0;i<5;++i) {char *text=oma_doc_metadata_field(i);fields<<QString::fromUtf8(text ? text : "");std::free(text);}
    char **names=oma_doc_metadata_tags();
    for(int i=0;names && names[i] && i<2048;++i) {
        char *value=oma_doc_metadata_value(names[i]);
        tags<<QVariantMap{{"tag",QString::fromUtf8(names[i])},{"value",QString::fromUtf8(value ? value : "").left(65536)}};
        std::free(value);
    }
    oma_doc_metadata_tags_free(names);
    return {{"id",oma_docs_id(oma_docs_current())},{"fields",fields},{"tags",tags},{"path",QString::fromUtf8(oma_doc_path())}};
}
bool DocumentActions::applyMetadata(int documentId,const QStringList &fields,bool clearOther) {
    if(active())return false;
    m_error.clear();
    if(documentId<0 || documentId!=oma_docs_id(oma_docs_current()) || fields.size()!=5)
        m_error=tr("This document is no longer active. Reopen File Information for the document you want to edit.");
    std::array<QByteArray,5> encoded;const char *values[5];char error[2048]={};
    if(m_error.isEmpty()) {
        for(int i=0;i<5;++i) {
            encoded[i]=fields[i].toUtf8();values[i]=encoded[i].constData();
            if(encoded[i].size()>65536 || fields[i].contains(QChar(0)))m_error=tr("A metadata field is too long or contains an invalid character.");
        }
    }
    if(m_error.isEmpty())m_error=m_prepare(false);
    if(m_error.isEmpty() && oma_doc_set_metadata_fields(values,clearOther,error,sizeof(error)))
        m_error=*error ? QString::fromUtf8(error) : tr("The metadata could not be updated. Your document has been kept.");
    m_refresh();emit changed();if(!m_error.isEmpty())emit blocked(m_error);
    return m_error.isEmpty();
}
int DocumentActions::indexOf(int id) {
    for(int i=0;i<oma_docs_count();++i)if(oma_docs_id(i)==id)return i;
    return -1;
}
QStringList DocumentActions::names() const {
    QStringList out;
    for(int id:saveTargets()) {
        const int index=indexOf(id);
        if(index>=0 && (oma_docs_is_dirty(index) || m_operation==Save || copying() || reverting()))out<<QFileInfo(QString::fromUtf8(oma_docs_path(index))).fileName();
    }
    return out;
}
QVector<int> DocumentActions::saveTargets() const {
    QVector<int> result=m_targets;
    if(!closing())return result;
    // Contents can be saved before a closing parent without closing extra tabs.
    // This also respects Close Others when the user keeps a contents document.
    for(int i=0;i<oma_docs_count();++i) {
        int owner=oma_docs_smart_owner(i);
        for(int depth=0;owner>=0 && depth<oma_docs_count();++depth) {
            if(m_targets.contains(owner)) {
                const int id=oma_docs_id(i);if(!result.contains(id))result<<id;
                break;
            }
            owner=oma_docs_smart_owner(indexOf(owner));
        }
    }
    return result;
}
QUrl DocumentActions::suggestedPath() const {
    const int index=indexOf(m_saving);
    if(index<0)return {};
    const QFileInfo file(QString::fromUtf8(oma_docs_path(index)));
    const QDir directory=file.isAbsolute() ? file.dir() : QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    return QUrl::fromLocalFile(directory.filePath(file.completeBaseName()+
        (copying() ? " copy.psd" : oma_docs_needs_save_as(index) && !oma_docs_is_untitled(index) ? " recovered.psd" : ".psd")));
}
bool DocumentActions::newImage(int width,int height,double resolution,int background) {
    if(active())return false;
    m_error=m_prepare(false);
    if(m_error.isEmpty() && oma_doc_new(width,height,resolution,background))
        m_error=tr("Could not create this image. Use 1–100,000 pixels per side, at most 268,435,456 pixels, and 1–9,600 ppi.");
    if(!m_error.isEmpty()) {emit changed();emit blocked(m_error);return false;}
    oma_doc_set_colour_metadata(ColourPipeline::instance()->metadata().toUtf8().constData());
    m_refresh();emit changed();return true;
}
bool DocumentActions::begin(Operation operation,int index) {
    SaveTraceScope trace("ui.operation-begin-prepare");
    // Refusing in silence is how a window that will not close becomes a
    // mystery: every press of the close button lands here, returns false and
    // says nothing at all. Say which of them is still running.
    if(active()) {
        emit blocked(operation==Quit
            ? tr("Another document operation is still running, so the application cannot close yet.")
            : tr("Another document operation is still running."));
        return false;
    }
    const QString reason=m_prepare(operation==Quit);
    if(!reason.isEmpty()) {emit blocked(reason);return false;}
    m_error.clear();
    m_original=oma_docs_id(oma_docs_current());
    if(operation==Quit)for(int i=0;i<oma_docs_count();++i)m_targets<<oma_docs_id(i);
    else {
        const int id=oma_docs_id(index);if(id<0)return false;m_targets<<id;
    }
    m_operation=operation;
    emit changed();
    return true;
}
void DocumentActions::save() {
    if(!begin(Save,oma_docs_current()))return;
    m_toSave=m_targets;saveNext();
}
void DocumentActions::saveAs() {
    if(!begin(Save,oma_docs_current()))return;
    m_saving=m_targets.first();choosePath();
}
void DocumentActions::saveCopy() {
    if(!begin(Copy,oma_docs_current()))return;
    m_saving=m_targets.first();choosePath();
}
bool DocumentActions::canRevert(int index) const {
    return oma_docs_id(index)>=0 && !oma_docs_is_untitled(index) && QFileInfo(QString::fromUtf8(oma_docs_path(index))).isAbsolute();
}
void DocumentActions::requestRevert(int index) {
    if(!canRevert(index) || !begin(Revert,index))return;
    if(oma_docs_is_dirty(index)) {m_confirming=true;emit changed();}
    else finish();
}
// ⚠️ These take a tab index from the tab strip's context menu, which starts
// at -1 until a tab is actually right-clicked. An out-of-range index must be
// a no-op: "keep none of them" and "everything to the right of nowhere" both
// come out as CLOSE EVERY DOCUMENT, which is the worst possible reading of a
// value that simply was not set.
static bool validDocIndex(int index) {
    return index >= 0 && index < oma_docs_count();
}
void DocumentActions::requestClose(int index) {
    if(!validDocIndex(index))return;
    if(!begin(Close,index))return;
    if(names().isEmpty())finish();else {m_confirming=true;emit changed();}
}
bool DocumentActions::beginClose(const QVector<int> &indexes) {
    if(active()) {emit blocked(tr("Another document operation is still running."));return false;}
    const QString reason=m_prepare(false);
    if(!reason.isEmpty()) {emit blocked(reason);return false;}
    m_error.clear();
    m_original=oma_docs_id(oma_docs_current());
    for(int index:indexes) {const int id=oma_docs_id(index);if(id>=0)m_targets<<id;}
    if(m_targets.isEmpty())return false;
    m_operation=Close;
    emit changed();
    return true;
}
void DocumentActions::requestCloseOthers(int keepIndex) {
    if(!validDocIndex(keepIndex))return;
    QVector<int> indexes;
    for(int i=0;i<oma_docs_count();++i)if(i!=keepIndex)indexes<<i;
    if(!beginClose(indexes))return;
    if(names().isEmpty())finish();else {m_confirming=true;emit changed();}
}
void DocumentActions::requestCloseRight(int index) {
    if(!validDocIndex(index))return;
    QVector<int> indexes;
    for(int i=index+1;i<oma_docs_count();++i)indexes<<i;
    if(!beginClose(indexes))return;
    if(names().isEmpty())finish();else {m_confirming=true;emit changed();}
}
void DocumentActions::requestCloseAll() {
    QVector<int> indexes;
    for(int i=0;i<oma_docs_count();++i)indexes<<i;
    if(!beginClose(indexes))return;
    if(names().isEmpty())finish();else {m_confirming=true;emit changed();}
}
void DocumentActions::requestQuit() {
    if(!begin(Quit,-1))return;
    if(names().isEmpty())finish();else {m_confirming=true;emit changed();}
}
void DocumentActions::saveChanges() {
    if(!active() || m_awaitingPath)return;
    if(m_retryPath) {choosePath();return;}
    m_confirming=false;m_error.clear();m_toSave.clear();
    emit changed();
    for(int id:saveTargets()) {
        const int index=indexOf(id);
        if(index>=0 && (oma_docs_is_dirty(index) || m_operation==Save || copying()))m_toSave<<id;
    }
    saveNext();
}
void DocumentActions::choosePath() {
    if(!active())return;
    if(m_saving<0) {
        m_toSave.clear();
        for(int id:saveTargets())if(indexOf(id)>=0 && (oma_docs_is_dirty(indexOf(id)) || m_operation==Save || copying()))m_toSave<<id;
        if(m_toSave.isEmpty()) {finish();return;}
        m_saving=m_toSave.takeFirst();
    }
    m_error.clear();m_confirming=false;m_awaitingPath=true;emit changed();
    emit savePathRequested(suggestedPath());
}
void DocumentActions::failure(const QString &error) {
    m_error=error;m_awaitingPath=false;m_confirming=true;emit changed();
}
QString DocumentActions::destinationError(const QUrl &url,int savingIndex) const {
    if(m_savePathGuard) {
        const QString reason=m_savePathGuard(url);
        if(!reason.isEmpty())return reason;
    }
    const auto destination=url.toLocalFile();
    for(int i=0;i<oma_docs_count();++i) {
        if(oma_docs_is_untitled(i))continue;
        const auto source=QString::fromUtf8(oma_docs_path(i));
        if(!DocumentPath::same(source,destination))continue;
        if(i!=savingIndex)
            return tr("Choose a different filename to protect the source of an open document.");
        const auto opened=QString::fromUtf8(oma_docs_source_identity(i));
        if(!opened.isEmpty() && DocumentPath::sourceIdentity(destination)!=opened)
            return tr("The source file changed on disk. Save under a different name to keep both versions.");
    }
    return {};
}
bool DocumentActions::write(const QUrl &url) {
    SaveTraceScope trace("ui.write-total");
    const int index=indexOf(m_saving);
    if(index<0) {failure(tr("This document is no longer open."));return false;}
    const QString suffix=QFileInfo(url.toLocalFile()).suffix().toLower();
    if(!url.isLocalFile() || (suffix!="psd" && suffix!="psb")) {
        failure(tr("Choose PSD or PSB to save an editable document."));return false;
    }
    const auto reason=destinationError(url,copying() ? -1 : index);
    if(!reason.isEmpty()) {failure(reason);return false;}
    if(oma_docs_select(index)) {failure(tr("The document is busy. Finish the current action and try again."));return false;}
    {SaveTraceScope trace("ui.pre-save-refresh");m_refresh();}
    {SaveTraceScope trace("ui.colour-metadata");oma_doc_set_colour_metadata(ColourPipeline::instance()->metadata().toUtf8().constData());}
    const auto path=url.toLocalFile().toUtf8();
    int failed;
    {SaveTraceScope trace("ui.engine-save");failed=copying() ? oma_doc_save_copy(path.constData()) : oma_doc_save_as(path.constData());}
    if(failed) {
        failure(tr("Could not save %1. Your document is still open. Try another location or cancel.").arg(QFileInfo(url.toLocalFile()).fileName()));
        m_refresh();return false;
    }
    {SaveTraceScope trace("ui.remember-and-settings");remember(url);}
    // Both callers continue directly into saveNext(), whose finish() restores
    // the selected document and refreshes it. Keep the intermediate refresh
    // only when another save may pause for a filename before that final step.
    if(!m_toSave.isEmpty()) {SaveTraceScope trace("ui.post-save-refresh");m_refresh();}
    return true;
}
bool DocumentActions::acceptPath(const QUrl &url) {
    if(!m_awaitingPath || !active())return false;
    m_awaitingPath=false;
    emit savePathDismissed();
    // Keep the chosen-path operation and the rest of the Save All queue on failure.
    m_retryPath=true;
    if(!write(url))return false;
    m_retryPath=false;
    m_saving=-1;saveNext();return true;
}
void DocumentActions::saveNext() {
    while(!m_toSave.isEmpty()) {
        auto depth=[&](int id) {
            int count=0;
            while((id=oma_docs_smart_owner(indexOf(id)))>=0 && count<oma_docs_count())++count;
            return count;
        };
        std::stable_sort(m_toSave.begin(),m_toSave.end(),[&](int a,int b) {return depth(a)>depth(b);});
        m_saving=m_toSave.takeFirst();const int index=indexOf(m_saving);
        if(index<0)continue;
        const int owner=oma_docs_smart_owner(index);
        if(!copying() && owner>=0) {
            if(oma_docs_select(index)) {failure(tr("The document is busy. Finish the current action and try again."));return;}
            m_refresh();
            oma_doc_set_colour_metadata(ColourPipeline::instance()->metadata().toUtf8().constData());
            if(oma_doc_save()) {failure(tr("Could not update the Smart Object source. Its contents are still open; unlock its instances and try again."));m_refresh();return;}
            m_refresh();
            // A previously clean parent becomes dirty when its contents save.
            // Only write it when it belongs to this Save/Close operation.
            if(saveTargets().contains(owner) && indexOf(owner)>=0 && oma_docs_is_dirty(indexOf(owner)) && !m_toSave.contains(owner))m_toSave<<owner;
            m_saving=-1;continue;
        }
        const QUrl path=QUrl::fromLocalFile(QString::fromUtf8(oma_docs_path(index)));
        const QString suffix=QFileInfo(path.toLocalFile()).suffix().toLower();
        if(copying() || oma_docs_needs_save_as(index) || (suffix!="psd" && suffix!="psb")) {choosePath();return;}
        if(!write(path))return;
        m_saving=-1;
    }
    finish();
}
void DocumentActions::discardChanges() {
    if((closing() || reverting()) && m_confirming)finish();
}
void DocumentActions::reset() {
    m_operation=None;m_retryPath=false;m_targets.clear();m_toSave.clear();m_saving=-1;
    m_confirming=false;m_awaitingPath=false;m_error.clear();
    emit savePathDismissed();
    emit changed();
}
void DocumentActions::cancel() {
    if(!active() || m_operation==Export || m_operation==Loading)return;
    const int original=indexOf(m_original);if(original>=0)oma_docs_select(original);
    reset();m_refresh();
}
void DocumentActions::finish() {
    SaveTraceScope trace("ui.finish-select-reset-refresh");
    const Operation operation=m_operation;
    if(operation==Close && !m_targets.isEmpty()) {
        for(int id:m_targets) {   // indices shift as tabs go; look each up by id
            const int index=indexOf(id);
            if(index>=0 && oma_docs_close(index)) {failure(tr("The document is busy. Finish the current action and try again."));m_refresh();return;}
        }
    } else if(operation==Revert && !m_targets.isEmpty()) {
        m_confirming=false;emit changed();
        const int index=indexOf(m_targets.first());
        if(index<0 || !loadWithProgress(QFileInfo(QString::fromUtf8(oma_docs_path(index))).fileName(),false,
                                       [&] {return oma_docs_revert(index);})) {
            failure(tr("Could not reload the file. Your current document is still open."));
            return;
        }
        reset();
        return;
    } else if(operation==Save || operation==Copy) {
        const int original=indexOf(m_original);if(original>=0)oma_docs_select(original);
    }
    reset();m_refresh();
    if(operation==Quit)emit quitApproved();
}

#include "exportactions.inc"
