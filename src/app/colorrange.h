#pragma once
#include <QObject>
#include <QString>
#include "../core/api/bridge.h"
class ColourPipeline;

class ColorRange : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString image READ image NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int positiveCount READ positiveCount NOTIFY changed)
    Q_PROPERTY(int negativeCount READ negativeCount NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canApply READ canApply NOTIFY changed)
public:
    explicit ColorRange(ColourPipeline &colour,QObject *parent=nullptr);
    ~ColorRange() override;
    QString image() const {return m_image;}
    QString preview() const {return m_preview;}
    QString error() const {return m_error;}
    int positiveCount() const {return m_options.positive_count;}
    int negativeCount() const {return m_options.negative_count;}
    bool busy() const {return m_busy;}
    bool canApply() const {return m_session && !m_busy && !m_preview.isEmpty() && (m_options.mode || positiveCount());}
    Q_INVOKABLE bool begin(bool merged);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool update(int mode,double fuzziness,double low,double high,bool invert,int operation);
    Q_INVOKABLE bool sample(double x,double y,int operation); // 0 replace samples, 1 add, 2 exclude
    Q_INVOKABLE void clearSamples();
    Q_INVOKABLE bool apply();
signals:
    void changed();
    void applied();
private:
    bool refresh();
    bool fail(const QString &message);
    ColourPipeline &m_colour;
    void *m_session=nullptr;
    OmaColorRangeOptions m_options{};
    QString m_image,m_preview,m_error;
    bool m_busy=false;
};
