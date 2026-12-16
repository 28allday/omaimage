#include "resourcemodel.h"
#include "colourpipeline.h"
#include <QSettings>
#include <QTransform>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <algorithm>

ResourceModel::ResourceModel(int kind, QObject *parent)
    : QAbstractListModel(parent), m_kind(kind)
{
    m_tileScale = qBound(1.0, QSettings().value(settingsKey("tileScale"), 1.0).toDouble(), 2.0);
    rebuild();
}

QString ResourceModel::resourceName(int libIndex) const
{
    const char *n = oma_res_name(m_kind, libIndex);
    return QString::fromUtf8(n ? n : "");
}

QString ResourceModel::settingsKey(const QString &leaf) const
{
    return QStringLiteral("resources/%1/%2").arg(m_kind).arg(leaf);
}

bool ResourceModel::isFavourite(int libIndex) const
{
    const QString name = resourceName(libIndex);
    return !name.isEmpty() && QSettings().value(settingsKey("favourites")).toStringList().contains(name);
}

void ResourceModel::setFavourite(int libIndex, bool on)
{
    const QString name = resourceName(libIndex);
    if (name.isEmpty()) return;
    QSettings settings;
    QStringList names = settings.value(settingsKey("favourites")).toStringList();
    if (on && !names.contains(name)) names << name;
    if (!on) names.removeAll(name);
    settings.setValue(settingsKey("favourites"), names);
    if (m_onlyFavourites) rebuild();
    else { const int row = m_rows.indexOf(libIndex); if (row >= 0) emit dataChanged(index(row), index(row), { FavouriteRole }); emit changed(); }
}

QString ResourceModel::tags(int libIndex) const
{
    const QString name = resourceName(libIndex);
    return name.isEmpty() ? QString() : QSettings().value(settingsKey("tags/" + name)).toString();
}

void ResourceModel::setTags(int libIndex, const QString &tags)
{
    const QString name = resourceName(libIndex);
    if (name.isEmpty()) return;
    QSettings settings;
    const QString clean = tags.trimmed();
    if (clean.isEmpty()) settings.remove(settingsKey("tags/" + name)); else settings.setValue(settingsKey("tags/" + name), clean);
    if (!m_filter.isEmpty()) rebuild();
    else { const int row = m_rows.indexOf(libIndex); if (row >= 0) emit dataChanged(index(row), index(row), { TagsRole }); emit changed(); }
}

void ResourceModel::setOnlyFavourites(bool on)
{
    if (m_onlyFavourites == on) return;
    m_onlyFavourites = on;
    rebuild();
}

void ResourceModel::setTileScale(double scale)
{
    const double clamped = qBound(1.0, scale, 2.0);
    if (qFuzzyCompare(clamped, m_tileScale)) return;
    m_tileScale = clamped;
    QSettings().setValue(settingsKey("tileScale"), clamped);
    emit changed();
}

ResourceModel::~ResourceModel()
{
    oma_brush_editor_free(m_editor);
    oma_gradient_editor_free(m_gradientEditor);
    oma_pattern_draft_free(m_patternDraft);
    oma_brush_editor_free(m_bitmapEditor);
    oma_brush_editor_free(m_pipeEditor);oma_brush_editor_free(m_pipeOriginal);
}

bool ResourceModel::beginBrush(int libIndex, bool duplicate)
{
    if (m_kind != 0) return false;
    if (oma_brush_is_pipe(libIndex)) return beginPipeBrush(libIndex,duplicate);
    if (oma_brush_is_bitmap(libIndex)) return editBitmapBrush(libIndex,duplicate);
    OmaBrushEditor *editor = oma_brush_editor_new(libIndex);
    if (!editor) return false;
    cancelBrush();
    cancelBitmapBrush();
    cancelPipeBrush();
    m_editor = editor;
    m_draftCopy = duplicate || !oma_brush_editor_can_update(editor);
    QString name = libIndex < 0 ? tr("Custom Brush") : QString::fromUtf8(oma_res_name(0, libIndex));
    if (libIndex >= 0 && m_draftCopy) name += tr(" copy");
    if (m_draftCopy) {
        const QString base = name;
        for (int suffix = 2;; ++suffix) {
            bool exists = false;
            for (int i = 0; i < count(); ++i)
                if (QString::fromUtf8(oma_res_name(0, i)) == name) { exists = true; break; }
            if (!exists) break;
            name = base + QStringLiteral(" %1").arg(suffix);
        }
    }
    ++m_draftRevision;
    emit draftChanged();
    emit brushEditorOpened(name);
    return true;
}

QVariantMap ResourceModel::brushDraft() const
{
    OmaBrushSpec s{};
    oma_brush_editor_get(m_editor, &s);
    return {{"shape", s.shape}, {"spikes", s.spikes}, {"spacing", s.spacing},
            {"diameter", s.diameter}, {"hardness", s.hardness * 100},
            {"aspect", s.aspect}, {"angle", s.angle}};
}

void ResourceModel::setBrushDraft(const QString &key, double value)
{
    if (!m_editor || !qIsFinite(value)) return;
    OmaBrushSpec s{};
    oma_brush_editor_get(m_editor, &s);
    if (key == "shape") s.shape = qRound(value);
    else if (key == "spikes") s.spikes = qRound(value);
    else if (key == "spacing") s.spacing = qRound(value);
    else if (key == "diameter") s.diameter = value;
    else if (key == "hardness") s.hardness = value / 100;
    else if (key == "aspect") s.aspect = value;
    else if (key == "angle") s.angle = value;
    else return;
    if (oma_brush_editor_set(m_editor, &s) != 0) return;
    ++m_draftRevision;
    emit draftChanged();
}

bool ResourceModel::saveBrush(const QString &name)
{
    char error[1024] = {};
    const int i = oma_brush_editor_save(m_editor, name.trimmed().toUtf8().constData(),
                                      m_draftCopy, error, sizeof(error));
    if (i < 0) {
        m_draftError = QString::fromUtf8(error);
        emit draftChanged();
        return false;
    }
    cancelBrush();
    m_filter.clear();
    rebuild();
    emit selected(m_kind, i);
    return true;
}

void ResourceModel::cancelBrush()
{
    oma_brush_editor_free(m_editor);
    m_editor = nullptr;
    m_draftError.clear();
    emit draftChanged();
}

QImage ResourceModel::brushPreview() const
{
    QImage image(192, 192, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    int w = 0, h = 0;
    if (oma_brush_editor_preview(m_editor, 192, image.bits(), &w, &h) == 0)
        return QImage(image.constBits(), w, h, w * 4, image.format()).copy();
    return image;
}

bool ResourceModel::beginGradient(int libIndex, bool duplicate)
{
    if (m_kind != 2) return false;
    OmaGradientEditor *editor = oma_gradient_editor_new(libIndex);
    if (!editor) return false;
    cancelGradient();
    m_gradientEditor = editor;
    m_draftCopy = duplicate || !oma_gradient_editor_can_update(editor);
    QString name = libIndex < 0 ? tr("Custom Gradient") : QString::fromUtf8(oma_res_name(2, libIndex));
    if (libIndex >= 0 && m_draftCopy) name += tr(" copy");
    if (m_draftCopy) {
        const QString base = name;
        for (int suffix = 2;; ++suffix) {
            bool exists = false;
            for (int i = 0; i < count(); ++i)
                if (QString::fromUtf8(oma_res_name(2, i)) == name) { exists = true; break; }
            if (!exists) break;
            name = base + QStringLiteral(" %1").arg(suffix);
        }
    }
    gradientDraftUpdated();
    emit gradientEditorOpened(name);
    return true;
}

QVariantList ResourceModel::gradientStops() const
{
    QVariantList stops;
    auto color = [](const double *c) {
        return QColor::fromRgbF(qBound(0., c[0], 1.), qBound(0., c[1], 1.), qBound(0., c[2], 1.));
    };
    for (int i = 0; i < oma_gradient_editor_count(m_gradientEditor); ++i) {
        OmaGradientStop s{};
        oma_gradient_editor_get(m_gradientEditor, i, &s);
        stops << QVariantMap{{"position", s.position * 100}, {"color", color(s.right_rgba)},
            {"leftColor", color(s.left_rgba)}, {"opacity", s.right_rgba[3] * 100},
            {"leftOpacity", s.left_rgba[3] * 100}, {"blend", s.blend}, {"coloring", s.coloring},
            {"midpoint", s.midpoint * 100}, {"leftSource", s.left_source}, {"source", s.right_source}};
    }
    return stops;
}

void ResourceModel::gradientDraftUpdated()
{
    ++m_draftRevision;
    m_draftError.clear();
    emit draftChanged();
}

void ResourceModel::moveGradientStop(int stop, double position)
{
    if (oma_gradient_editor_move(m_gradientEditor, stop, position / 100) == 0) gradientDraftUpdated();
}

void ResourceModel::colorGradientStop(int stop, const QColor &color, int side)
{
    if (!color.isValid()) return;
    const double rgba[] = {color.redF(), color.greenF(), color.blueF(), 1};
    if (oma_gradient_editor_color(m_gradientEditor, stop, side, rgba, 0) == 0) gradientDraftUpdated();
}

void ResourceModel::opacityGradientStop(int stop, double opacity, int side)
{
    const double rgba[] = {0, 0, 0, opacity / 100};
    if (oma_gradient_editor_color(m_gradientEditor, stop, side, rgba, 1) == 0) gradientDraftUpdated();
}

int ResourceModel::addGradientStop(double position)
{
    const int i = oma_gradient_editor_add(m_gradientEditor, position / 100);
    if (i >= 0) gradientDraftUpdated();
    return i;
}

bool ResourceModel::removeGradientStop(int stop)
{
    if (oma_gradient_editor_remove(m_gradientEditor, stop) != 0) return false;
    gradientDraftUpdated();
    return true;
}

void ResourceModel::setGradientTransition(int stop, int blend, int coloring, double midpoint)
{
    if (oma_gradient_editor_transition(m_gradientEditor, stop, blend, coloring, midpoint / 100) == 0)
        gradientDraftUpdated();
}

bool ResourceModel::saveGradient(const QString &name)
{
    char error[1024] = {};
    const int i = oma_gradient_editor_save(m_gradientEditor, name.trimmed().toUtf8().constData(),
                                         m_draftCopy, error, sizeof(error));
    if (i < 0) {
        m_draftError = QString::fromUtf8(error);
        emit draftChanged();
        return false;
    }
    cancelGradient();
    m_filter.clear();
    rebuild();
    emit selected(m_kind, i);
    return true;
}

void ResourceModel::cancelGradient()
{
    oma_gradient_editor_free(m_gradientEditor);
    m_gradientEditor = nullptr;
    m_draftError.clear();
    emit draftChanged();
}

QImage ResourceModel::gradientPreview() const
{
    if (!m_gradientEditor) {
        QImage empty(640,64,QImage::Format_ARGB32_Premultiplied);
        empty.fill(Qt::transparent);
        return empty;
    }
    return ColourPipeline::instance()->gradientPreview(m_gradientEditor, 640, 64);
}

bool ResourceModel::beginPattern(bool selection)
{
    if (m_kind != 1) return false;
    char error[1024] = {};
    int w=0,h=0;
    std::unique_ptr<float,decltype(&std::free)> pixels(
        oma_pattern_capture(selection,&w,&h,error,sizeof(error)),&std::free);
    if (!pixels) {
        m_draftError = QString::fromUtf8(error);
        emit draftChanged();
        return false;
    }
    ColourPipeline::instance()->encodeSrgb(pixels.get(),w,h);
    QImage baseImage(w,h,QImage::Format_RGBA8888);
    if (baseImage.isNull()) { m_draftError=tr("Not enough memory to capture this pattern."); emit draftChanged(); return false; }
    auto *rgba=baseImage.bits();
    for (qsizetype i=0;i<qsizetype(w)*h*4;++i) {
        const float v=pixels.get()[i];
        rgba[i]=std::lround(std::clamp(std::isfinite(v) ? v : 0.f,0.f,1.f)*255.f);
    }
    OmaPatternDraft *next=oma_pattern_draft_new(rgba,w,h);
    if (!next) { m_draftError=tr("Could not create the pattern."); emit draftChanged(); return false; }
    oma_pattern_draft_free(m_patternDraft);
    m_patternDraft=next;
    m_patternBase=baseImage;
    m_patternSelection=selection; m_patternEditing=false; m_draftCopy=true;
    resetPattern();
    m_draftError.clear(); ++m_draftRevision;
    QString name=tr("Custom Pattern");
    const QString base=name;
    for(int suffix=2;;++suffix) {
        bool exists=false;
        for(int i=0;i<count();++i) if(name==QString::fromUtf8(oma_res_name(1,i))) { exists=true; break; }
        if(!exists) break;
        name=base+QStringLiteral(" %1").arg(suffix);
    }
    emit draftChanged();
    emit patternEditorOpened(name);
    return true;
}

QVariantMap ResourceModel::patternDraft() const
{
    return {{"width",m_patternWidth},{"height",m_patternHeight},{"selection",m_patternSelection},
        {"editing",m_patternEditing},{"baseWidth",m_patternBase.width()},{"baseHeight",m_patternBase.height()},
        {"turns",m_patternTurns},{"flipX",m_patternFlipX},{"flipY",m_patternFlipY},
        {"offsetX",m_patternOffsetX},{"offsetY",m_patternOffsetY},{"smooth",m_patternSmooth}};
}

bool ResourceModel::editPattern(int libIndex,bool duplicate)
{
    if (m_kind!=1) return false;
    OmaPatternDraft *draft=oma_pattern_draft_edit(libIndex);
    if (!draft) { m_draftError=tr("Could not open this pattern for editing. Choose a tile up to 10,000 pixels per side and 64 million pixels in total."); emit draftChanged(); return false; }
    int w=0,h=0;
    std::unique_ptr<unsigned char,decltype(&std::free)> pixels(oma_pattern_draft_pixels(draft,&w,&h),&std::free);
    QImage base=pixels ? QImage(pixels.get(),w,h,w*4,QImage::Format_RGBA8888).copy() : QImage();
    if (base.isNull()) { oma_pattern_draft_free(draft); m_draftError=tr("Not enough memory to edit this pattern."); emit draftChanged(); return false; }
    QString name=QString::fromUtf8(oma_res_name(1,libIndex));
    cancelPattern(); m_patternDraft=draft; m_patternBase=base; m_patternEditing=true;
    m_draftCopy=duplicate || !oma_pattern_draft_can_update(draft);
    if (m_draftCopy) {
        name+=tr(" copy");const QString stem=name;
        for(int suffix=2;;++suffix) {
            bool exists=false;
            for(int i=0;i<count();++i) if(name==QString::fromUtf8(oma_res_name(1,i))) { exists=true; break; }
            if(!exists) break;
            name=stem+QStringLiteral(" %1").arg(suffix);
        }
    }
    resetPattern(); emit patternEditorOpened(name); return true;
}

bool ResourceModel::transformPattern(int w,int h,int turns,bool flipX,bool flipY,int offsetX,int offsetY,bool smooth)
{
    if (!m_patternDraft || m_patternBase.isNull()) return false;
    if(w<1 || h<1 || w>10000 || h>10000 || qint64(w)*h>64000000 || turns<0 || turns>3) {
        m_draftError=tr("Patterns can be up to 10,000 pixels per side and 64 million pixels in total."); emit draftChanged(); return false;
    }
    offsetX=(offsetX%w+w)%w; offsetY=(offsetY%h+h)%h;
    // Always start from the original tile: changing a size never resamples an earlier draft.
    Qt::Orientations flips;
    if(flipX) flips|=Qt::Horizontal;
    if(flipY) flips|=Qt::Vertical;
    QImage image=m_patternBase.transformed(QTransform().rotate(turns*90)).flipped(flips);
    if(!image.isNull() && image.size()!=QSize(w,h)) {
        if(smooth) image=ColourPipeline::instance()->resizeSrgbTile(image,w,h);
        else {
            // QImage::scaled can round RGB at low alpha even in Fast mode.
            // Copy straight RGBA samples directly, including invisible RGB.
            QImage resized(w,h,QImage::Format_RGBA8888);
            if(!resized.isNull()) for(int y=0;y<h;++y) {
                const int sy=qint64(2*y+1)*image.height()/(2*h);
                const auto *row=image.constScanLine(sy);auto *dest=resized.scanLine(y);
                for(int x=0;x<w;++x) {
                    const int sx=qint64(2*x+1)*image.width()/(2*w);
                    memcpy(dest+x*4,row+sx*4,4);
                }
            }
            image=resized;
        }
    }
    if(!image.isNull() && (offsetX || offsetY)) {
        QImage shifted(w,h,QImage::Format_RGBA8888);
        if(!shifted.isNull()) for(int y=0;y<h;++y) {
            const auto *row=image.constScanLine((y-offsetY+h)%h);auto *dest=shifted.scanLine(y);
            memcpy(dest+offsetX*4,row,size_t(w-offsetX)*4);
            memcpy(dest,row+(w-offsetX)*4,size_t(offsetX)*4);
        }
        image=shifted;
    }
    if(image.isNull() || oma_pattern_draft_replace(m_patternDraft,image.constBits(),w,h)) {
        m_draftError=tr("Not enough memory to transform this pattern. Try a smaller size.");emit draftChanged();return false;
    }
    // No-op and Reset preserve the original native channel layout and bytes, too.
    if(w==m_patternBase.width() && h==m_patternBase.height() && !turns && !flipX && !flipY && !offsetX && !offsetY)
        oma_pattern_draft_reset(m_patternDraft);
    m_patternWidth=w;m_patternHeight=h;m_patternTurns=turns;m_patternFlipX=flipX;m_patternFlipY=flipY;
    m_patternOffsetX=offsetX;m_patternOffsetY=offsetY;m_patternSmooth=smooth;
    m_draftError.clear();++m_draftRevision;emit draftChanged();return true;
}

void ResourceModel::resetPattern()
{
    if (!m_patternDraft) return;
    oma_pattern_draft_reset(m_patternDraft);
    m_patternWidth=m_patternBase.width();m_patternHeight=m_patternBase.height();
    m_patternTurns=m_patternOffsetX=m_patternOffsetY=0;
    m_patternFlipX=m_patternFlipY=false;m_patternSmooth=true;
    m_draftError.clear();++m_draftRevision;emit draftChanged();
}

QImage ResourceModel::patternPreview() const
{
    std::vector<float> pixels(256*256*4);
    int w=0,h=0;
    if (oma_pattern_draft_preview(m_patternDraft,256,256,pixels.data(),&w,&h)==0)
        return ColourPipeline::instance()->render(pixels.data(),w,h);
    QImage empty(1,1,QImage::Format_ARGB32_Premultiplied); empty.fill(Qt::transparent);
    return empty;
}

bool ResourceModel::savePattern(const QString &name)
{
    char error[1024] = {};
    const int i=oma_pattern_draft_save(m_patternDraft,name.trimmed().toUtf8().constData(),m_draftCopy,error,sizeof(error));
    if(i<0) { m_draftError=QString::fromUtf8(error); emit draftChanged(); return false; }
    cancelPattern(); m_filter.clear(); rebuild();
    emit selected(m_kind,i);
    return true;
}

void ResourceModel::cancelPattern()
{
    oma_pattern_draft_free(m_patternDraft); m_patternDraft=nullptr;
    m_patternBase=QImage();m_patternEditing=m_patternSelection=false;
    m_patternWidth=m_patternHeight=m_patternTurns=m_patternOffsetX=m_patternOffsetY=0;
    m_patternFlipX=m_patternFlipY=false;m_patternSmooth=true;m_draftCopy=false;m_draftError.clear();
    emit draftChanged();
}

bool ResourceModel::beginBitmapBrush(bool selection)
{
    if (m_kind != 0) return false;
    cancelBrush();
    cancelBitmapBrush();
    cancelPipeBrush();
    m_draftCopy=true;
    if (!captureBitmapBrush(selection)) return false;
    QString name=tr("Image Brush");
    const QString base=name;
    for(int suffix=2;;++suffix) {
        bool exists=false;
        for(int i=0;i<count();++i) if(name==QString::fromUtf8(oma_res_name(0,i))) { exists=true; break; }
        if(!exists) break;
        name=base+QStringLiteral(" %1").arg(suffix);
    }
    emit bitmapBrushEditorOpened(name);
    return true;
}

bool ResourceModel::captureBitmapBrush(bool selection)
{
    if (m_kind != 0 || m_bitmapEditing) return false;
    char error[1024]={}; int w=0,h=0;
    std::unique_ptr<float,decltype(&std::free)> pixels(
        oma_brush_capture(selection,&w,&h,error,sizeof(error)),&std::free);
    if (!pixels) { m_draftError=QString::fromUtf8(error); emit draftChanged(); return false; }
    // Define darkness from sRGB artwork, independently of the viewing transform.
    ColourPipeline::instance()->encodeSrgb(pixels.get(),w,h);
    QImage source(w,h,QImage::Format_RGBA8888);
    if (source.isNull()) { m_draftError=tr("Not enough memory to capture this brush."); emit draftChanged(); return false; }
    for (qsizetype i=0;i<qsizetype(w)*h*4;++i) {
        const float v=pixels.get()[i];
        source.bits()[i]=std::lround(std::clamp(std::isfinite(v) ? v : 0.f,0.f,1.f)*255.f);
    }
    m_bitmapSource=source; m_bitmapSelection=selection;
    setBitmapBrushDraft(m_bitmapMode,m_bitmapSpacing);
    return m_bitmapEditor != nullptr;
}

void ResourceModel::setBitmapBrushDraft(int mode, int spacing)
{
    if (m_bitmapSource.isNull() || mode<0 || mode>1 || spacing<1 || spacing>500) return;
    if (m_bitmapEditor && (m_bitmapEditing || (mode==m_bitmapMode && m_bitmapSource.cacheKey()==m_bitmapSourceKey))) {
        oma_brush_editor_set_spacing(m_bitmapEditor,spacing);
        m_bitmapSpacing=spacing; m_draftError.clear(); emit draftChanged(); return;
    }
    const int w=m_bitmapSource.width(),h=m_bitmapSource.height();
    QByteArray mask(qsizetype(w)*h,Qt::Uninitialized);
    bool hasInk=false;
    for(qsizetype i=0;i<mask.size();++i) {
        const auto *p=m_bitmapSource.constBits()+i*4;
        const double darkness=1.0-(.2126*p[0]+.7152*p[1]+.0722*p[2])/255.0;
        const auto alpha=static_cast<unsigned char>(std::lround(p[3]*(mode==0 ? darkness : 1.0)));
        mask[i]=char(alpha); hasInk |= alpha>0;
    }
    OmaBrushEditor *next=oma_brush_editor_from_mask(reinterpret_cast<const unsigned char *>(mask.constData()),w,h,spacing);
    if (!next) { m_draftError=tr("Could not create the brush tip."); emit draftChanged(); return; }
    oma_brush_editor_free(m_bitmapEditor); m_bitmapEditor=next;
    m_bitmapMode=mode; m_bitmapSpacing=spacing; m_bitmapHasInk=hasInk;
    m_bitmapSourceKey=m_bitmapSource.cacheKey();
    m_draftError.clear(); ++m_draftRevision; emit draftChanged();
}

QVariantMap ResourceModel::bitmapBrushDraft() const
{
    const QSize size=m_bitmapEditing ? m_bitmapRendered.size() : m_bitmapSource.size();
    return {{"width",size.width()},{"height",size.height()},
        {"pipeFrame",m_bitmapForPipe},
        {"editing",m_bitmapEditing},{"color",m_bitmapColor},{"baseWidth",m_bitmapSource.width()},{"baseHeight",m_bitmapSource.height()},
        {"turns",m_bitmapTurns},{"flipX",m_bitmapFlipX},{"flipY",m_bitmapFlipY},{"smooth",m_bitmapSmooth},
        {"cropX",m_bitmapCrop.x()},{"cropY",m_bitmapCrop.y()},{"cropWidth",m_bitmapCrop.width()},{"cropHeight",m_bitmapCrop.height()},
        {"selection",m_bitmapSelection},{"mode",m_bitmapMode},{"spacing",m_bitmapSpacing},{"hasInk",m_bitmapHasInk}};
}

bool ResourceModel::editBitmapBrush(int index,bool duplicate)
{
    if(m_kind!=0 || !oma_brush_is_bitmap(index))return false;
    OmaBrushEditor *editor=oma_brush_editor_new(index);int w=0,h=0,color=0,spacing=25;
    std::unique_ptr<unsigned char,decltype(&std::free)> rgba(oma_brush_editor_pixels(editor,&w,&h,&color,&spacing),&std::free);
    QImage base=rgba ? QImage(rgba.get(),w,h,w*4,QImage::Format_RGBA8888).copy() : QImage();
    if(base.isNull()) { oma_brush_editor_free(editor);m_draftError=tr("Choose a static bitmap tip up to 4096 pixels per side.");emit draftChanged();return false; }
    QString name=QString::fromUtf8(oma_res_name(0,index));
    cancelBrush();cancelBitmapBrush();cancelPipeBrush();m_bitmapEditor=editor;m_bitmapSource=base;m_bitmapEditing=true;m_bitmapColor=color;
    m_bitmapInitialSpacing=std::clamp(spacing,1,500);
    m_draftCopy=duplicate || !oma_brush_editor_can_update(editor);
    if(m_draftCopy) {
        name+=tr(" copy");const QString stem=name;
        for(int suffix=2;;++suffix) {
            bool exists=false;for(int i=0;i<count();++i)if(name==QString::fromUtf8(oma_res_name(0,i))) {exists=true;break;}
            if(!exists)break;name=stem+QStringLiteral(" %1").arg(suffix);
        }
    }
    resetBitmapBrush();emit bitmapBrushEditorOpened(name);return true;
}

bool ResourceModel::transformBitmapBrush(int w,int h,int turns,bool flipX,bool flipY,int cx,int cy,int cw,int ch,bool smooth)
{
    if(!m_bitmapEditing || !m_bitmapEditor)return false;
    if(w<1 || h<1 || w>4096 || h>4096 || turns<0 || turns>3 || cx<0 || cy<0 || cw<1 || ch<1 ||
       cx>m_bitmapSource.width()-cw || cy>m_bitmapSource.height()-ch) {
        m_draftError=tr("Keep the crop inside the original tip and the output between 1 and 4096 pixels per side.");emit draftChanged();return false;
    }
    QImage tip=m_bitmapSource.copy(cx,cy,cw,ch).transformed(QTransform().rotate(turns*90));
    tip=tip.flipped((flipX ? Qt::Horizontal : Qt::Orientations()) | (flipY ? Qt::Vertical : Qt::Orientations()));
    if(tip.size()!=QSize(w,h)) {
        if(smooth) tip=ColourPipeline::instance()->resizeSrgbTile(tip,w,h,false);
        else {
            QImage resized(w,h,QImage::Format_RGBA8888);
            if(!resized.isNull())for(int y=0;y<h;++y) {
                const auto *row=tip.constScanLine(qint64(2*y+1)*tip.height()/(2*h));auto *dest=resized.scanLine(y);
                for(int x=0;x<w;++x)memcpy(dest+x*4,row+(qint64(2*x+1)*tip.width()/(2*w))*4,4);
            }
            tip=resized;
        }
    }
    if(tip.isNull() || oma_brush_editor_replace(m_bitmapEditor,tip.constBits(),w,h,m_bitmapColor)) {
        m_draftError=tr("Could not transform this brush tip. Your draft is still available.");emit draftChanged();return false;
    }
    m_bitmapRendered=tip;m_bitmapCrop=QRect(cx,cy,cw,ch);m_bitmapTurns=turns;
    m_bitmapFlipX=flipX;m_bitmapFlipY=flipY;m_bitmapSmooth=smooth;m_bitmapHasInk=false;
    for(qsizetype i=3;i<tip.sizeInBytes();i+=4)if(tip.constBits()[i]) {m_bitmapHasInk=true;break;}
    m_draftError.clear();++m_draftRevision;emit draftChanged();return true;
}

void ResourceModel::resetBitmapBrush()
{
    if(!m_bitmapEditing)return;
    setBitmapBrushDraft(m_bitmapMode,m_bitmapInitialSpacing);
    transformBitmapBrush(m_bitmapSource.width(),m_bitmapSource.height(),0,false,false,0,0,m_bitmapSource.width(),m_bitmapSource.height(),true);
}

QImage ResourceModel::bitmapBrushPreview() const
{
    if(m_bitmapEditing && !m_bitmapRendered.isNull())
        return m_bitmapRendered.width()<=256 && m_bitmapRendered.height()<=256 ? m_bitmapRendered : m_bitmapRendered.scaled(256,256,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QImage image(256,256,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
    int w=0,h=0;
    if (oma_brush_editor_preview(m_bitmapEditor,256,image.bits(),&w,&h)==0)
        return QImage(image.constBits(),w,h,w*4,image.format()).copy();
    return image;
}

bool ResourceModel::saveBitmapBrush(const QString &name)
{
    if (!m_bitmapEditor || !m_bitmapHasInk) {
        m_draftError=tr("This tip is empty. Choose Transparency or capture an image with visible marks.");
        emit draftChanged(); return false;
    }
    char error[1024]={};
    if(m_bitmapForPipe) {
        if(!pipeChanged(oma_brush_pipe_set_frame(m_pipeEditor,m_pipeFrameEditing,m_bitmapEditor)))return false;
        cancelBitmapBrush();return true;
    }
    const int i=oma_brush_editor_save(m_bitmapEditor,name.trimmed().toUtf8().constData(),m_draftCopy,error,sizeof(error));
    if(i<0) { m_draftError=QString::fromUtf8(error); emit draftChanged(); return false; }
    cancelBitmapBrush(); m_filter.clear(); rebuild(); emit selected(m_kind,i);
    return true;
}

void ResourceModel::cancelBitmapBrush()
{
    oma_brush_editor_free(m_bitmapEditor); m_bitmapEditor=nullptr;
    m_bitmapSource=QImage(); m_bitmapSourceKey=0; m_bitmapMode=0; m_bitmapSpacing=25;
    m_bitmapRendered=QImage();m_bitmapEditing=m_bitmapColor=m_bitmapFlipX=m_bitmapFlipY=false;
    m_bitmapForPipe=false;m_pipeFrameEditing=-1;
    m_bitmapSmooth=true;m_bitmapTurns=0;m_bitmapCrop=QRect();
    m_bitmapSelection=false; m_bitmapHasInk=false; m_draftError.clear(); emit draftChanged();
}

#include "brushpipe.inc"
#include "resourcerecovery.inc"

QString ResourceModel::currentName() const
{
    const int i = oma_res_current(m_kind);
    const char *n = i >= 0 ? oma_res_name(m_kind, i) : nullptr;
    return n ? QString::fromUtf8(n) : QString();
}

void ResourceModel::setFilter(const QString &f)
{
    if (f == m_filter) return;
    m_filter = f;
    rebuild();
}

void ResourceModel::rebuild()
{
    beginResetModel();
    m_rows.clear();
    const int n = oma_res_count(m_kind);
    const QStringList favourites = QSettings().value(settingsKey("favourites")).toStringList();
    for (int i = 0; i < n; i++) {
        const QString name = resourceName(i);
        if (m_onlyFavourites && !favourites.contains(name)) continue;
        // the filter matches the name or any tag the user gave it
        if (m_filter.isEmpty() || name.contains(m_filter, Qt::CaseInsensitive) ||
            tags(i).contains(m_filter, Qt::CaseInsensitive))
            m_rows << i;
    }
    endResetModel();
    emit changed();
}

int ResourceModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant ResourceModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
    const int li = m_rows[index.row()];
    switch (role) {
    case NameRole: { const char *n = oma_res_name(m_kind, li); return QString::fromUtf8(n ? n : ""); }
    case LibIndexRole: return li;
    case CurrentRole: return li == oma_res_current(m_kind);
    case FavouriteRole: return isFavourite(li);
    case TagsRole: return tags(li);
    }
    return {};
}

QHash<int, QByteArray> ResourceModel::roleNames() const
{
    return { { NameRole, "name" }, { LibIndexRole, "libIndex" }, { CurrentRole, "current" }, { FavouriteRole, "favourite" }, { TagsRole, "tags" } };
}

bool ResourceModel::select(int libIndex)
{
    if (oma_res_select(m_kind, libIndex) != 0) return false;
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(m_rows.size() - 1), { CurrentRole });
    emit changed();
    emit selected(m_kind, libIndex);
    return true;
}

int ResourceModel::importFile(const QUrl &url)
{
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    const int i = oma_res_import(m_kind, path.toUtf8().constData());
    rebuild();
    if (i >= 0) emit selected(m_kind, i);
    return i;
}

bool ResourceModel::deleteCurrent()
{
    const int i = currentIndex();
    if (i < 0 || oma_res_delete(m_kind, i) != 0) return false;
    rebuild();
    emit selected(m_kind, currentIndex());
    return true;
}

QImage ResourceThumbProvider::requestImage(const QString &id, QSize *size,
                                           const QSize &requestedSize)
{
    Q_UNUSED(requestedSize);
    static constexpr int MAXW = 96, MAXH = 96;   // 2x the on-screen tile
    const QString key = id.section(QLatin1Char('?'), 0, 0);
    if(key.startsWith(QLatin1String("pipe-frame/"))) {
        QImage preview=m_brushes->pipeFramePreview(key.section('/',1,1).toInt());
        if(size)*size=preview.size();return preview;
    }
    if (key == QLatin1String("bitmap-brush-editor")) {
        const QImage preview=m_brushes->bitmapBrushPreview();
        if (size) *size=preview.size();
        return preview;
    }
    if (key == QLatin1String("pattern-editor")) {
        const QImage preview = m_patterns->patternPreview();
        if (size) *size = preview.size();
        return preview;
    }
    if (key == QLatin1String("editor") || key == QLatin1String("gradient-editor")) {
        const QImage preview = key == QLatin1String("editor") ? m_brushes->brushPreview() : m_gradients->gradientPreview();
        if (size) *size = preview.size();
        return preview;
    }
    const int kind = key.section(QLatin1Char('/'), 0, 0).toInt();
    const int li = key.section(QLatin1Char('/'), 1, 1).toInt();
    // a gradient is a strip, not a square
    const int maxW = MAXW, maxH = kind == 2 ? MAXH / 3 : MAXH;

    if (kind == 1 || kind == 2) {
        QImage image = ColourPipeline::instance()->resourceThumbnail(kind, li, maxW, maxH);
        if (image.isNull()) { image = QImage(1,1,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent); }
        if (size) *size = image.size();
        return image;
    }
    QByteArray buf(MAXW * MAXH * 4, 0);
    int w = 0, h = 0;
    QImage img;
    auto *dest = reinterpret_cast<unsigned char *>(buf.data());
    if (oma_res_thumbnail(kind, li, maxW, maxH, dest, &w, &h) == 0 && w > 0 && h > 0) {
        img = QImage(reinterpret_cast<const uchar *>(buf.constData()),
                     w, h, w * 4, QImage::Format_ARGB32_Premultiplied).copy();
    } else {
        img = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
    }
    if (size) *size = img.size();
    return img;
}
