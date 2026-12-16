#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

// Packages carry their own QML and colour data. The compiled source location
// is only the development fallback; an explicit runtime never borrows it.
inline QString omaResourcePath(const QString &relative,const QString &development)
{
    const QString requested=qEnvironmentVariable("OMAIMAGE_DATA_DIR");
    if(!requested.isEmpty())return QDir(requested).absoluteFilePath(relative);
    const QDir installed(QCoreApplication::applicationDirPath()+"/../../share/omaimage");
    if(installed.exists())return installed.absoluteFilePath(relative);
    // A build that recorded its sources by relative path (the engine build in build/core) finds
    // them beside the build tree instead.
    if(!QFileInfo::exists(development)) {
        for(const char *up:{"/../../src/","/../src/"}) {
            const QString beside=QDir::cleanPath(QCoreApplication::applicationDirPath()+up+relative);
            if(QFileInfo::exists(beside))return beside;
        }
    }
    return development;
}
