#pragma once
// RAW development: decodes through src/raw, shows a live proxy while
// the settings move, and hands the result to the engine as a Smart Object
// whose source is the RAW file plus these settings. Also the engine's
// developer: when a document needs a develop it has no cache for, the engine
// calls back here for the rows.
#include <QImage>
#include <QObject>
#include <QQuickImageProvider>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <memory>
#include <functional>
#include "../raw/rawdevelop.h"

class ColourPipeline;

class RawController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool editing READ editing NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QString cameraInfo READ cameraInfo NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QStringList nameFilters READ nameFilters CONSTANT)
public:
    enum Purpose { OpenDocument, PlaceLayer, EditLayer };
    explicit RawController(ColourPipeline &colour,QObject *parent=nullptr);
    ~RawController() override;
    void installDeveloper();                       // once, after the engine is up
    using DevelopHandler = std::function<bool(const QString &, bool, const std::function<int()> &)>;
    void setDevelopHandler(DevelopHandler handler) { m_develop = std::move(handler); }

    bool active() const { return m_active; }
    bool busy() const { return m_busy; }
    bool ready() const { return m_active && !m_busy && m_proxy; }
    bool editing() const { return m_purpose==EditLayer; }
    QString error() const { return m_error; }
    QString fileName() const { return m_fileName; }
    QString cameraInfo() const { return m_cameraInfo; }
    int revision() const { return m_revision; }
    QVariantMap settings() const;
    QStringList nameFilters() const;

    Q_INVOKABLE bool accepts(const QUrl &url) const;
    // Queue files for developing; the dialog is asked for through requested().
    Q_INVOKABLE bool openFile(const QUrl &url,bool asLayer);
    Q_INVOKABLE bool editLayer(int layerId);
    Q_INVOKABLE void set(const QString &name,double value);
    Q_INVOKABLE void setAsShot(bool on);
    Q_INVOKABLE void setCurvePoint(int index,double value);
    Q_INVOKABLE void setMixer(int band,const QString &control,double value);
    Q_INVOKABLE void resetCurve();
    Q_INVOKABLE void resetMixer();
    Q_INVOKABLE void reset();
    Q_INVOKABLE QStringList lensProfiles(const QString &search) const;
    Q_INVOKABLE bool selectLens(const QString &name);
    Q_INVOKABLE void rotate(int direction);
    Q_INVOKABLE void crop(double x,double y,double endX,double endY);
    Q_INVOKABLE void resetSpatial(const QString &section);
    Q_INVOKABLE void drawMask(int index,bool radial,double x,double y,double endX,double endY);
    Q_INVOKABLE void setMask(int index,const QString &name,double value);
    Q_INVOKABLE void removeMask(int index);
    Q_INVOKABLE void showMask(int index);
    Q_INVOKABLE void inspectDetail(double u,double v);
    Q_INVOKABLE void fitPreview();
    // u, v: position in the preview, 0..1. Sets a custom balance that makes it neutral.
    Q_INVOKABLE bool pickNeutral(double u,double v);
    Q_INVOKABLE bool apply();
    Q_INVOKABLE void cancel();

    QImage preview();                              // the proxy through the chain and the display transform
    bool loadBlocking(const QString &path,Purpose purpose,int layerId=-1);
    static QByteArray toJson(const omaraw::Settings &settings);
    static omaraw::Settings fromJson(const QByteArray &json);
signals:
    void changed();
    void settingsChanged();
    void previewChanged();
    void requested();                              // show the dialog
    void applied();
    void blocked(const QString &message);
private:
    void begin(const QString &path,Purpose purpose,int layerId,const omaraw::Settings &settings);
    void finishDecode(quint64 ticket,std::shared_ptr<const omaraw::Frame> frame,const QString &error,const QString &cacheKey);
    void adopt(std::shared_ptr<const omaraw::Frame> frame);
    void next();
    void touch();
    void updateSpatial(omaraw::Spatial spatial);
    int m_overlay=-1;
    double m_inspectU=-1,m_inspectV=-1;

    ColourPipeline &m_colour;
    DevelopHandler m_develop;
    std::shared_ptr<const omaraw::Frame> m_frame,m_proxy;
    omaraw::Settings m_settings;
    double m_asShotTemperature=6500,m_asShotTint=0;
    QString m_path,m_fileName,m_cameraInfo,m_error;
    QList<QPair<QString,bool>> m_queue;
    Purpose m_purpose=OpenDocument;
    int m_layerId=-1,m_documentId=-1,m_revision=0;
    quint64 m_ticket=0;
    bool m_active=false,m_busy=false;
};

// image://rawpreview/<revision>: the revision only defeats the image cache.
class RawPreviewProvider : public QQuickImageProvider {
public:
    explicit RawPreviewProvider(RawController *raw):QQuickImageProvider(QQuickImageProvider::Image),m_raw(raw) {}
    QImage requestImage(const QString &,QSize *size,const QSize &) override {
        QImage image=m_raw->preview();
        if(size)*size=image.size();
        return image;
    }
private:
    RawController *m_raw;
};
