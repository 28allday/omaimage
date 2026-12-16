#pragma once
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QSet>
#include <QRegularExpression>
#include <QVariantList>
#include <functional>

// Small user libraries use atomic replacement. Invalid existing files remain
// untouched until repaired; a parse failure must never become an empty save.
class SavedPresets {
public:
    QString file,error;
    QVariantList rows;
    bool readable=true;
    explicit SavedPresets(const QString &name,std::function<bool(const QVariantMap&)> validate) {
        file=QFileInfo(QSettings().fileName()).dir().filePath(name);
        QFile f(file);if(!f.exists())return;
        if(!f.open(QIODevice::ReadOnly) || f.size()>4*1024*1024){reject();return;}
        QJsonParseError parse;auto doc=QJsonDocument::fromJson(f.readAll(),&parse);auto obj=doc.object();
        if(parse.error!=QJsonParseError::NoError || obj["version"].toInt()!=1 || !obj["presets"].isArray()){reject();return;}
        auto loaded=obj["presets"].toArray().toVariantList();QSet<QString> names;
        if(loaded.size()>256){reject();return;}
        for(const auto &v:loaded){const auto row=v.toMap();const QString name=row["name"].toString();
            if(!validName(name) || names.contains(name.toCaseFolded()) || !validate(row)){reject();return;}
            names.insert(name.toCaseFolded());}
        rows=loaded;
    }
    static bool validName(const QString &name){return !name.trimmed().isEmpty() && name==name.trimmed() && name.size()<=64 && !name.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"));}
    bool save(const QVariantList &next){
        if(!readable){error="Repair the existing library before saving changes.";return false;}
        if(next.size()>256){error="This library is full. Remove a preset before adding another.";return false;}
        QByteArray bytes=QJsonDocument(QJsonObject{{"version",1},{"presets",QJsonArray::fromVariantList(next)}}).toJson();
        if(bytes.size()>4*1024*1024){error="This library is full.";return false;}
        QSaveFile f(file);if(!QDir().mkpath(QFileInfo(file).absolutePath()) || !f.open(QIODevice::WriteOnly) || f.write(bytes)!=bytes.size() || !f.commit()){error="Could not save the library. Check its folder is writable.";return false;}
        rows=next;error.clear();return true;
    }
private:
    void reject(){readable=false;error="The saved library could not be read. Its file has been preserved.";}
};
