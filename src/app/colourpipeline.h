#pragma once

#include <QObject>
#include <QColor>
#include <QImage>
#include <QStringList>
#include <QVariantMap>
#include <memory>

// Suite colour boundary: unassociated, float linear Rec.709 RGB, D65.
// Document/profile conversion belongs to the engine; viewing never edits it.
class ColourPipeline : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString configPath READ configPath NOTIFY changed)
    Q_PROPERTY(QString configName READ configName NOTIFY changed)
    Q_PROPERTY(QString configId READ configId NOTIFY changed)
    Q_PROPERTY(QString display READ display NOTIFY changed)
    Q_PROPERTY(QString view READ view NOTIFY changed)
    Q_PROPERTY(double exposure READ exposure NOTIFY changed)
    Q_PROPERTY(QStringList displays READ displays NOTIFY changed)
    Q_PROPERTY(QStringList views READ views NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    Q_PROPERTY(QString inputSpace READ inputSpace NOTIFY fileSpacesChanged)
    Q_PROPERTY(QString assumedCmykProfile READ assumedCmykProfile NOTIFY fileSpacesChanged)
    Q_PROPERTY(QString outputSpace READ outputSpace NOTIFY fileSpacesChanged)
    Q_PROPERTY(QStringList fileSpaces READ fileSpaces NOTIFY changed)
    Q_PROPERTY(bool proofEnabled READ proofEnabled NOTIFY proofChanged)
    Q_PROPERTY(bool gamutWarning READ gamutWarning NOTIFY proofChanged)
    Q_PROPERTY(QString proofProfile READ proofProfile NOTIFY proofChanged)
    Q_PROPERTY(QString proofProfileName READ proofProfileName NOTIFY proofChanged)
    Q_PROPERTY(int proofIntent READ proofIntent NOTIFY proofChanged)
    Q_PROPERTY(bool proofBlackPoint READ proofBlackPoint NOTIFY proofChanged)
    Q_PROPERTY(QString proofError READ proofError NOTIFY proofChanged)
public:
    explicit ColourPipeline(QObject *parent = nullptr);
    ~ColourPipeline() override;
    static ColourPipeline *instance();
    static QString defaultConfigPath();
    QString configPath() const;
    QString configName() const;
    QString configId() const;
    QString display() const;
    QString view() const;
    double exposure() const;
    QStringList displays() const;
    QStringList views() const;
    QString error() const { return m_error; }
    int revision() const { return m_revision; }
    bool loadSettings();
    // Atomic: all processors must compile before the active state changes.
    Q_INVOKABLE bool configure(const QString &path, const QString &display = {},
                               const QString &view = {}, double exposure = 0,
                               bool persist = true,const QString &input = {},const QString &output = {});
    QString assumedCmykProfile() const { return property("omaAssumedCmykProfile").toString(); }
    Q_INVOKABLE bool configureWithCmyk(const QString &path,const QString &display,const QString &view,
                                       double exposure,bool persist,const QString &input,const QString &output,
                                       const QString &assumedCmykProfile);
    Q_INVOKABLE QVariantMap inspect(const QString &path, const QString &display = {});
    Q_INVOKABLE QColor swatch(const QColor &encodedSrgb) const;
    Q_INVOKABLE QString metadata() const;
    Q_INVOKABLE QString documentProfile() const;
    QString inputSpace() const { return m_inputSpace; }
    QString outputSpace() const { return m_outputSpace; }
    QStringList fileSpaces() const;
    Q_INVOKABLE bool setFileSpaces(const QString &input,const QString &output,bool persist=true);
    // Soft proofing simulates an output device on the display, after the
    // view transform. Without a readable profile it stays off: a proof that
    // silently did nothing would be worse than none.
    bool proofEnabled() const { return m_proofEnabled; }
    bool gamutWarning() const { return m_gamutWarning; }
    QString proofProfile() const { return m_proofProfile; }
    QString proofProfileName() const { return m_proofProfileName; }
    int proofIntent() const { return m_proofIntent; }
    bool proofBlackPoint() const { return m_proofBlackPoint; }
    QString proofError() const { return m_proofError; }
    Q_INVOKABLE bool setProofProfile(const QString &path);
    Q_INVOKABLE void setProofEnabled(bool);
    Q_INVOKABLE void setGamutWarning(bool);
    Q_INVOKABLE void setProofIntent(int);
    Q_INVOKABLE void setProofBlackPoint(bool);
    Q_INVOKABLE QStringList proofIntentNames() const;
    // The display proofs through a table baked from the Little CMS transform;
    // this reports how far the two are apart. Empty while no proof is active.
    QVariantMap proofAccuracy(int samples=20000) const;
    void *inputProcessor(const unsigned char *icc,int size,bool working,const char *path,char *error,int errorSize);
    int exportFile(const QString &path);
    int exportFile(const QString &path,const QVariantMap &options);
    Q_INVOKABLE bool layeredDuotone() const;
    Q_INVOKABLE QVariantMap exportDefaults(const QString &format) const;
    Q_INVOKABLE QString exportOptionsError(const QString &path,const QVariantMap &options) const;
    QImage exportPreviewFile(const QString &path);
    int importFileInfo(const char *path,int imageId,char *error,int errorSize);
    bool importClipboardImage(const QImage &image);
    QImage clipboardImage() const;
    // mode: 0 automatic, -1 original CPU reference; 1/2 GPU-module diagnostics.
    QImage render(float *linearRgba, int width, int height, int mode = 0) const;
    QVariantMap previewCalibration(int width,int height) const;
    void primeGpu() const;   // start this view's calibration before a document needs it
    QImage readRegion(int x, int y, int width, int height) const;
    bool readRegionInto(const QRect &region, QImage &display, QPoint destination) const;
    // Opaque const OCIO processor reference for the engine-owned canvas.
    const void *canvasProcessor() const;
    // The active proof's table for that canvas, valid until the proof next
    // changes (the revision says when); false while nothing is proofed.
    bool canvasProof(const float **nodes,int *edge,float alarm[3],bool *warn,quint64 *revision) const;
    QImage readLinearRegion(const QRect &region) const;
    QImage documentThumbnail(int width,int height) const; // document thread; bounded linear preview
    QImage layerThumbnail(int layerId, int width, int height) const;
    QImage resourceThumbnail(int kind, int index, int width, int height) const;
    QImage gradientPreview(void *editor, int width, int height) const;
    // For SDR system clipboard / ordinary file output. Never includes a view.
    void encodeSrgb(float *rgba, int width, int height) const;
    // Periodic bilinear resampling in linear light, with independent coverage.
    QImage resizeSrgbTile(const QImage &source, int width, int height, bool wrap = true) const;
    // Display-path instrumentation (cheap counters, always on). The linear
    // read and the colour transform are separate costs and must be reported
    // separately: the projection read is engine work, the transform is ours,
    // and only the second one is a candidate for the GPU.
    struct Stats {
        long readCalls=0;        // readRegion() calls
        long readMicros=0;       // oma_doc_read_linear
        long renderCalls=0;      // render() calls
        long renderMicros=0;     // colour transform + 8-bit packing
        long renderPixels=0;     // pixels through the transform
        long gpuTiles=0,cpuTiles=0,warmTiles=0;  // per-tile transform decisions
        long gpuRefused=0;                       // admitted, then the transform declined
        long packMicros=0;                       // float result -> display pixels, on the CPU
    };
    static void resetStats();
    static Stats stats();
signals:
    void changed();
    void errorChanged();
    void fileSpacesChanged();
    void proofChanged();
private:
    void renderInto(float *rgba, int width, int height, int mode, QImage &out, QPoint destination) const;
    struct State;
    std::unique_ptr<State> m_state;
    QString m_error;
    int m_revision = 0;
    QString m_inputSpace = QStringLiteral("Automatic (ICC)");
    QString m_outputSpace = QStringLiteral("Source profile");
    bool m_previewImport=false;
    // The view whose canvas has already been refreshed for a GPU decision.
    QString m_gpuRefreshed;
    bool m_proofEnabled=false,m_gamutWarning=false,m_proofBlackPoint=true;
    int m_proofIntent=0; // index into proofIntentNames()
    QString m_proofProfile,m_proofProfileName,m_proofError;
    void rebuildProof();
    quint64 m_proofRevision=0;
    static ColourPipeline *s_instance;
};
