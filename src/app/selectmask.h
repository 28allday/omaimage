#pragma once
#include <QObject>
#include <QImage>
#include <QVariantList>
#include "../core/api/bridge.h"
class ColourPipeline;

class SelectMask : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString preview READ preview NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canApply READ canApply NOTIFY changed)
    Q_PROPERTY(int imageWidth READ imageWidth NOTIFY changed)
    Q_PROPERTY(int imageHeight READ imageHeight NOTIFY changed)
public:
    explicit SelectMask(ColourPipeline &colour,QObject *parent=nullptr);
    ~SelectMask() override;
    QString preview() const {return m_preview;}
    QString error() const {return m_error;}
    bool busy() const {return m_busy;}
    bool canApply() const {return m_session && m_valid && !m_busy;}
    int imageWidth() const {return m_width;}
    int imageHeight() const {return m_height;}
    Q_INVOKABLE bool begin();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool update(int radius,int smooth,int shift,double feather,double contrast,double cleanup,int colorRadius);
    Q_INVOKABLE bool stroke(const QVariantList &points,double diameter,int mode);
    Q_INVOKABLE bool undoBrush();
    Q_INVOKABLE bool resetBrushes();
    Q_INVOKABLE void setView(int mode,double opacity,bool original);
    Q_INVOKABLE bool apply(int output);
signals:
    void changed();
    void applied();
private:
    bool calculate();
    bool result(int status);
    void refreshImages();
    void renderView();
    ColourPipeline &m_colour;
    void *m_session=nullptr;
    OmaSelectMaskOptions m_options{};
    QImage m_source,m_cutout,m_mask;
    QString m_preview,m_error;
    bool m_busy=false,m_valid=false,m_original=false;
    int m_view=0,m_width=0,m_height=0;
    double m_opacity=.5;
};
