// Resource libraries — the Brushes / Patterns / Gradients panels. One
// model per kind over the engine's data factory; a filter narrows the
// rows by name; select() sets the context's brush / pattern / gradient.
#pragma once

#include <QAbstractListModel>
#include <QQuickImageProvider>
#include <QString>
#include <QUrl>
#include <QVector>
#include <QVariantMap>
#include <QColor>
#include <QJsonObject>
#include "../core/api/bridge.h"

class ResourceModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int kind READ kind CONSTANT)
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY changed)   // library index, -1
    Q_PROPERTY(QString currentName READ currentName NOTIFY changed)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY changed)
    // Favourites, tags and the tile size are the application's own notes
    // about the engine's resources, kept by name in the settings.
    Q_PROPERTY(bool onlyFavourites READ onlyFavourites WRITE setOnlyFavourites NOTIFY changed)
    Q_PROPERTY(double tileScale READ tileScale WRITE setTileScale NOTIFY changed)
    Q_PROPERTY(QVariantMap brushDraft READ brushDraft NOTIFY draftChanged)
    Q_PROPERTY(QVariantList gradientStops READ gradientStops NOTIFY draftChanged)
    Q_PROPERTY(int draftRevision READ draftRevision NOTIFY draftChanged)
    Q_PROPERTY(bool draftUpdatesCurrent READ draftUpdatesCurrent NOTIFY draftChanged)
    Q_PROPERTY(QString draftError READ draftError NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap patternDraft READ patternDraft NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap bitmapBrushDraft READ bitmapBrushDraft NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap pipeDraft READ pipeDraft NOTIFY draftChanged)
public:
    enum Roles { NameRole = Qt::UserRole + 1, LibIndexRole, CurrentRole, FavouriteRole, TagsRole };
    explicit ResourceModel(int kind, QObject *parent = nullptr);
    ~ResourceModel() override;

    int kind() const { return m_kind; }
    bool hasDraft() const { return m_editor || m_gradientEditor || m_patternDraft || m_bitmapEditor || m_pipeEditor; }
    QStringList draftTypes() const;
    // Session files are private scratch state, never library imports. The
    // caller verifies/synchronizes their files before publishing a manifest.
    QJsonObject checkpointDraft(const QString &directory,QString &error) const;
    bool restoreDraft(const QJsonObject &state,const QString &directory,QString &error);
    int count() const { return oma_res_count(m_kind); }
    int currentIndex() const { return oma_res_current(m_kind); }
    QString currentName() const;
    QString filter() const { return m_filter; }
    void setFilter(const QString &f);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE bool select(int libIndex);
    Q_INVOKABLE bool selectStep(int step, bool edge = false) {
        if (m_rows.isEmpty()) return false;
        const int current = m_rows.indexOf(currentIndex());
        const int row = edge ? (step < 0 ? 0 : int(m_rows.size())-1) : qBound(0, current+step, int(m_rows.size())-1);
        return select(m_rows[row]);
    }
    bool onlyFavourites() const { return m_onlyFavourites; }
    void setOnlyFavourites(bool on);
    double tileScale() const { return m_tileScale; }
    void setTileScale(double scale);
    Q_INVOKABLE bool isFavourite(int libIndex) const;
    Q_INVOKABLE void setFavourite(int libIndex, bool on);
    Q_INVOKABLE QString tags(int libIndex) const;
    Q_INVOKABLE void setTags(int libIndex, const QString &tags);
    Q_INVOKABLE void rebuild();
    // import a file (a QUrl or a path); the new entry becomes the pick
    Q_INVOKABLE int importFile(const QUrl &url);
    Q_INVOKABLE bool currentDeletable() const { const int i = currentIndex(); return i >= 0 && oma_res_deletable(m_kind, i) != 0; }
    Q_INVOKABLE bool deleteCurrent();
    Q_INVOKABLE bool currentEditable() const { return m_kind == 0 ? oma_brush_editable(currentIndex()) : currentIndex() >= 0; }
    Q_INVOKABLE bool beginBrush(int libIndex = -1, bool duplicate = false);
    Q_INVOKABLE void setBrushDraft(const QString &key, double value);
    Q_INVOKABLE bool saveBrush(const QString &name);
    Q_INVOKABLE void cancelBrush();
    QVariantMap brushDraft() const;
    int draftRevision() const { return m_draftRevision; }
    bool draftUpdatesCurrent() const { return !m_bitmapForPipe && !m_draftCopy && (m_kind == 2 ? oma_gradient_editor_can_update(m_gradientEditor) : m_kind == 1 ? oma_pattern_draft_can_update(m_patternDraft) : oma_brush_editor_can_update(m_bitmapEditor ? m_bitmapEditor : m_editor)); }
    QString draftError() const { return m_draftError; }
    QImage brushPreview() const;
    Q_INVOKABLE bool beginGradient(int libIndex = -1, bool duplicate = false);
    Q_INVOKABLE void moveGradientStop(int stop, double position);
    Q_INVOKABLE void colorGradientStop(int stop, const QColor &color, int side = 0);
    Q_INVOKABLE void opacityGradientStop(int stop, double opacity, int side = 0);
    Q_INVOKABLE int addGradientStop(double position);
    Q_INVOKABLE bool removeGradientStop(int stop);
    Q_INVOKABLE void setGradientTransition(int stop, int blend, int coloring, double midpoint);
    Q_INVOKABLE bool saveGradient(const QString &name);
    Q_INVOKABLE void cancelGradient();
    QVariantList gradientStops() const;
    QImage gradientPreview() const;
    Q_INVOKABLE bool beginPattern(bool selection = false);
    Q_INVOKABLE bool editPattern(int libIndex, bool duplicate = false);
    Q_INVOKABLE bool transformPattern(int width, int height, int turns, bool flipX, bool flipY,
                                      int offsetX, int offsetY, bool smooth);
    Q_INVOKABLE void resetPattern();
    Q_INVOKABLE bool savePattern(const QString &name);
    Q_INVOKABLE void cancelPattern();
    QVariantMap patternDraft() const;
    QImage patternPreview() const;
    Q_INVOKABLE bool beginBitmapBrush(bool selection = false);
    Q_INVOKABLE bool editBitmapBrush(int libIndex, bool duplicate = false);
    Q_INVOKABLE bool transformBitmapBrush(int width, int height, int turns, bool flipX, bool flipY,
                                          int cropX, int cropY, int cropWidth, int cropHeight, bool smooth);
    Q_INVOKABLE void resetBitmapBrush();
    Q_INVOKABLE bool captureBitmapBrush(bool selection);
    Q_INVOKABLE void setBitmapBrushDraft(int mode, int spacing);
    Q_INVOKABLE bool saveBitmapBrush(const QString &name);
    Q_INVOKABLE void cancelBitmapBrush();
    QVariantMap bitmapBrushDraft() const;
    QImage bitmapBrushPreview() const;
    Q_INVOKABLE bool beginPipeBrush(int libIndex,bool duplicate=false);
    Q_INVOKABLE bool newPipeBrush();
    Q_INVOKABLE void cancelPipeBrush();
    Q_INVOKABLE void resetPipeBrush();
    Q_INVOKABLE bool savePipeBrush(const QString &name);
    Q_INVOKABLE bool editPipeFrame(int frame);
    Q_INVOKABLE bool capturePipeFrame(bool selection=false);
    Q_INVOKABLE bool addPipeFrame(int libIndex);
    Q_INVOKABLE bool duplicatePipeFrame(int frame);
    Q_INVOKABLE bool removePipeFrame(int frame);
    Q_INVOKABLE bool movePipeFrame(int from,int to);
    Q_INVOKABLE bool setPipeLayout(const QVariantList &layout);
    Q_INVOKABLE void setPipeSpacing(int spacing);
    Q_INVOKABLE int previewPipeFrame(double pressure,double direction,double velocity,double xtilt,double ytilt,bool reset=false);
    Q_INVOKABLE QVariantList pipeSources() const;
    QVariantMap pipeDraft() const;
    QImage pipeFramePreview(int frame) const;

signals:
    void changed();
    void selected(int kind, int libIndex);
    void draftChanged();
    void brushEditorOpened(const QString &name);
    void gradientEditorOpened(const QString &name);
    void patternEditorOpened(const QString &name);
    void bitmapBrushEditorOpened(const QString &name);
    void pipeBrushEditorOpened(const QString &name);

private:
    int m_kind;
    QString m_filter;
    bool m_onlyFavourites = false;
    double m_tileScale = 1.0;
    QString resourceName(int libIndex) const;
    QString settingsKey(const QString &leaf) const;
    QVector<int> m_rows;   // library indices that pass the filter
    OmaBrushEditor *m_editor = nullptr;
    OmaGradientEditor *m_gradientEditor = nullptr;
    OmaPatternDraft *m_patternDraft = nullptr;
    OmaBrushEditor *m_bitmapEditor = nullptr;
    OmaBrushEditor *m_pipeEditor=nullptr,*m_pipeOriginal=nullptr;
    bool m_pipeCopy=true,m_bitmapForPipe=false;
    int m_pipeFrameEditing=-1;
    QVariantList m_pipeFrames;
    QVector<QImage> m_pipePreviews;
    bool pipeChanged(int result=0);
    bool openPipe(OmaBrushEditor *editor,const QString &name,bool copy);
    QImage m_bitmapSource;
    QImage m_bitmapRendered;
    bool m_bitmapEditing=false, m_bitmapColor=false, m_bitmapFlipX=false, m_bitmapFlipY=false, m_bitmapSmooth=true;
    int m_bitmapTurns=0, m_bitmapInitialSpacing=25;
    QRect m_bitmapCrop;
    int m_bitmapMode = 0, m_bitmapSpacing = 25;
    bool m_bitmapSelection = false, m_bitmapHasInk = false;
    qint64 m_bitmapSourceKey = 0;
    int m_patternWidth = 0, m_patternHeight = 0;
    bool m_patternSelection = false;
    QImage m_patternBase;
    bool m_patternEditing = false, m_patternFlipX = false, m_patternFlipY = false, m_patternSmooth = true;
    int m_patternTurns = 0, m_patternOffsetX = 0, m_patternOffsetY = 0;
    void gradientDraftUpdated();
    bool m_draftCopy = false;
    int m_draftRevision = 0;
    QString m_draftError;
};

// image://reslib/<kind>/<index>[?rev]
class ResourceThumbProvider : public QQuickImageProvider {
public:
    explicit ResourceThumbProvider(ResourceModel *brushes, ResourceModel *gradients, ResourceModel *patterns)
        : QQuickImageProvider(QQuickImageProvider::Image), m_brushes(brushes), m_gradients(gradients), m_patterns(patterns) {}
    QImage requestImage(const QString &id, QSize *size,
                        const QSize &requestedSize) override;
private:
    ResourceModel *m_brushes;
    ResourceModel *m_gradients;
    ResourceModel *m_patterns;
};
