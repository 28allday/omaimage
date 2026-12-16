#pragma once
#include <QString>
#include <QStringList>
#include <QMap>
#include <QVector>

// Pango markup is the native source of truth. Runs use Qt's UTF-16 positions;
// no HTML conversion or per-character rasterization is involved.
class TextRuns {
public:
    using Attributes=QMap<QString,QString>;
    struct Run {int start=0,end=0;Attributes attributes;};
    QString text,error;
    QVector<Run> runs;
    Attributes empty;
    bool read(const QString &markup,const QString &plain,double defaultSize);
    double defaultSizePoints() const {return m_defaultSize;}
    QString markup() const;
    Attributes at(int position,bool preceding=false) const;
    void replace(int position,int removed,const QString &inserted,const Attributes &typing);
    void format(int start,int end,const Attributes &attributes,const QStringList &remove={});
    void clear(int start,int end);
    static bool boundary(const QString &text,int index);
private:
    double m_defaultSize=30; // Points, like inherited Pango markup sizes.
    void compact();
};
