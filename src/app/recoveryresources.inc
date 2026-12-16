bool SessionRecovery::hasWork() const {
    if(oma_docs_count()>0)return true;
    for(auto *model:m_resourceModels)if(model && model->hasDraft())return true;
    return !m_stagedTokens.isEmpty();
}

void SessionRecovery::attachResources(ResourceModel &brushes,ResourceModel &patterns,ResourceModel &gradients,QObject *window) {
    if(m_resourceModels[0])return;
    m_resourceModels={&brushes,&patterns,&gradients};m_window=window;
    if(window)connect(window,SIGNAL(stagedDraftsChanged()),this,SLOT(stagedChanged()));
    for(int kind=0;kind<3;++kind) {
        auto update=[this,kind] {
            QJsonObject tokens;
            for(const auto &key:m_resourceModels[kind]->draftTypes())tokens[key]=m_resourceTokens[kind].contains(key) ? m_resourceTokens[kind][key] : QJsonValue(uuid());
            if(tokens!=m_resourceTokens[kind]) {m_resourceSavedAt[kind]=-1;m_resourceAttemptedAt[kind]=-1;}
            m_resourceTokens[kind]=tokens;++m_resourceRevision[kind];
            if(!m_restoringDrafts)reconcile();
            emit changed();
        };
        connect(m_resourceModels[kind],&ResourceModel::draftChanged,this,update);update();
    }
    stagedChanged();
}

void SessionRecovery::stagedChanged() {
    QVariant result;QJsonObject tokens;
    const int shapeEpoch=m_window ? m_window->property("shapeDraftEpoch").toInt() : -1;
    if(m_window && QMetaObject::invokeMethod(m_window,"stagedUiKinds",Q_RETURN_ARG(QVariant,result))) {
        if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
        for(const auto &value:result.toList()) {
            const auto key=value.toString();
            if(key=="pressure" || key=="shape")tokens[key]=m_stagedTokens.contains(key) && (key!="shape" || m_shapeEpoch==shapeEpoch)
                ? m_stagedTokens.value(key) : QJsonValue(uuid());
        }
    }
    m_shapeEpoch=shapeEpoch;m_stagedTokens=tokens;
    if(!m_restoringDrafts)reconcile();
    emit changed();
}

QJsonObject SessionRecovery::stagedUi(QString &error) const {
    error.clear();if(m_stagedTokens.isEmpty())return {};
    if(auto *focus=QGuiApplication::focusObject();focus && focus->property("inputMethodComposing").toBool()) {
        error=tr("Finish the current text composition before copying editor drafts.");return {};
    }
    QVariant result;
    if(!m_window || !QMetaObject::invokeMethod(m_window,"stagedUiState",Q_RETURN_ARG(QVariant,result))) {
        error=tr("The staged editor controls could not be copied.");return {};
    }
    if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
    const auto states=QJsonObject::fromVariantMap(result.toMap());QJsonObject staged;
    for(const auto &key:m_stagedTokens.keys()) {
        QJsonObject record{{"token",m_stagedTokens.value(key)},{"state",states.value(key)}};
        if(key=="shape") {
            record["revision"]=m_window->property("shapeDraftRevision").toString();
            const auto previous=m_staged.value(key).toObject();
            if(previous["token"]==record["token"] && previous["revision"]==record["revision"])record["blobs"]=previous["blobs"];
        }
        staged[key]=record;
    }
    if(!validStaged(staged,false)) {error=tr("The staged editor controls could not be copied.");return {};}
    return staged;
}

bool SessionRecovery::checkpointStaged(QJsonObject staged) {
    // Document codecs can pump events. Never revive an editor deliberately
    // closed or replaced since the manual checkpoint captured its controls.
    staged=currentStaged(staged);
    QString newFile;
    auto abandon=[&](const QString &message) {
        if(!newFile.isEmpty() && !journalFiles(m_records,m_resources,m_staged).contains(newFile))QFile::remove(m_directory+"/"+newFile);
        return fail(message);
    };
    auto shape=staged.value("shape").toObject();
    if(!shape.isEmpty() && !shape.contains("blobs")) {
        const QStorageInfo storage(m_directory);
        if(storage.isValid() && storage.bytesAvailable()<64*1024*1024)
            return fail(tr("Recovery storage has less than 64 MB free. Earlier snapshots have been kept."));
        QVariant result;
        if(!m_window || !QMetaObject::invokeMethod(m_window,"stagedUiGeometry",Q_RETURN_ARG(QVariant,result)))
            return fail(tr("The shape geometry could not be copied."));
        if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
        const auto geometry=QJsonObject::fromVariantMap(result.toMap());
        const auto data=QJsonDocument(geometry).toJson(QJsonDocument::Compact);
        if(geometry["version"].toInt()!=1 || !geometry["sources"].isArray() || !geometry["geometry"].isObject() || data.size()>maximumShape)
            return fail(tr("The shape geometry is incomplete or exceeds the recovery limit."));
        newFile="shape-"+uuid()+".json";QFile file(m_directory+"/"+newFile);
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly))return fail(tr("A private shape recovery file could not be created."));
        if(!file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) || file.write(data)!=data.size() || !file.flush() || ::fsync(file.handle())) {
            file.close();return abandon(tr("The shape recovery file could not be saved. Earlier copies have been kept."));
        }
        file.close();const auto hash=digest(file.fileName(),true);
        if(hash.isEmpty() || !syncDirectory(m_directory))return abandon(tr("The shape recovery file could not be verified. Earlier copies have been kept."));
        shape["blobs"]=QJsonArray{QJsonObject{{"file",newFile},{"bytes",data.size()},{"sha256",QString::fromLatin1(hash)}}};
        staged["shape"]=shape;
    }
    if(!validStaged(staged))return abandon(tr("The staged editor controls could not be copied."));
    qint64 total=resourceBytes(m_resources)+stagedBytes(staged);
    for(const auto &value:m_records)total+=value.toObject()["bytes"].toVariant().toLongLong();
    if(total>m_policy.maximumBytes)return abandon(tr("This session exceeds the recovery storage limit (%1 MB). Earlier copies have been kept.").arg(m_policy.maximumBytes/(1024*1024)));
    if(!publish(m_records,m_resources,staged))return abandon(m_error);
    cleanFiles(m_directory,journalFiles(m_records,m_resources,m_staged));return true;
}

QJsonObject SessionRecovery::currentStaged(const QJsonObject &staged) const {
    QJsonObject current;
    for(const auto &key:staged.keys())if(m_stagedTokens.contains(key) && staged.value(key).toObject()["token"]==m_stagedTokens.value(key))current[key]=staged.value(key);
    return current;
}

bool SessionRecovery::restoreStaged(const QJsonObject &states,QString &error) {
    if(states.isEmpty())return true;
    QVariant result;
    if(m_window && QMetaObject::invokeMethod(m_window,"restoreStagedUi",Q_RETURN_ARG(QVariant,result),Q_ARG(QVariant,states.toVariantMap())) && result.toBool())return true;
    rollbackStaged();error=tr("The staged editor controls could not be restored. The earlier session has been kept.");return false;
}

void SessionRecovery::rollbackStaged() {
    if(m_window)QMetaObject::invokeMethod(m_window,"closeStagedUi");
}

QJsonObject SessionRecovery::resourceUi(QString &error) const {
    error.clear();
    bool active=false;for(auto *model:m_resourceModels)if(model && model->hasDraft())active=true;
    if(!active)return {{"version",1},{"dialogs",QJsonObject{}}};
    if(auto *focus=QGuiApplication::focusObject();focus && focus->property("inputMethodComposing").toBool()) {
        error=tr("Finish the current text composition before copying resource drafts.");return {};
    }
    QVariant result;
    if(!m_window || !QMetaObject::invokeMethod(m_window,"resourceDraftUi",Q_RETURN_ARG(QVariant,result))) {
        error=tr("The resource editor controls could not be copied.");return {};
    }
    if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
    const auto state=QJsonObject::fromVariantMap(result.toMap());
    if(state["version"].toInt()!=1 || !state["dialogs"].isObject()) {
        error=tr("The resource editor controls could not be copied.");return {};
    }
    return state;
}

QJsonArray SessionRecovery::currentResources(const QJsonArray &resources) const {
    QJsonArray current;
    for(const auto &value:resources) {
        const int kind=value.toObject()["kind"].toInt(-1);
        if(kind<0 || kind>2)continue;
        const auto item=filteredResource(value.toObject(),m_resourceTokens[kind]);
        if(!item.isEmpty())current.append(item);
    }
    return current;
}

bool SessionRecovery::checkpointResource(int kind,const QJsonObject &ui) {
    auto *model=m_resourceModels[kind];if(!model || !model->hasDraft())return true;
    const auto allDialogs=ui["dialogs"].toObject();QJsonObject dialogs;
    for(const auto &key:model->draftTypes()) {
        if(!allDialogs[key].isObject() || allDialogs[key].toObject().isEmpty())
            return fail(tr("Wait for the resource editor to finish opening before copying its draft."));
        dialogs[key]=allDialogs[key];
    }
    const QJsonObject controls{{"version",1},{"dialogs",dialogs}};
    QJsonArray resources;QJsonObject previous;
    for(const auto &value:m_resources) {
        if(value.toObject()["kind"].toInt()==kind)previous=value.toObject();
        else resources.append(value);
    }
    const auto revision=QString::number(m_resourceRevision[kind]);
    if(previous["revision"].toString()==revision && previous["tokens"].toObject()==m_resourceTokens[kind]) {
        if(previous["ui"].toObject()==controls)return true;
        previous["ui"]=controls;resources.append(previous);
        return publish(m_records,resources,m_staged); // Names/text do not rewrite image buffers.
    }
    const QStorageInfo storage(m_directory);
    if(storage.isValid() && storage.bytesAvailable()<64*1024*1024)
        return fail(tr("Recovery storage has less than 64 MB free. Earlier snapshots have been kept."));
    QElapsedTimer elapsed;elapsed.start();QString error;
    const auto state=model->checkpointDraft(m_directory,error);
    if(state.isEmpty())return fail(tr("Could not copy the resource draft: %1").arg(error));
    QSet<QString> newFiles;QJsonArray blobs;
    auto abandon=[&](const QString &message) {
        const auto adopted=journalFiles(m_records,m_resources,m_staged);
        for(const auto &name:newFiles)if(!adopted.contains(name))QFile::remove(m_directory+"/"+name);
        return fail(message);
    };
    for(const auto &file:state["files"].toArray())newFiles.insert(file.toString());
    for(const auto &name:newFiles) {
        const auto path=m_directory+"/"+name,hash=QString::fromLatin1(digest(path,true));
        if(hash.isEmpty())return abandon(tr("A resource recovery file could not be verified. Earlier copies have been kept."));
        blobs.append(QJsonObject{{"file",name},{"bytes",QFileInfo(path).size()},{"sha256",hash}});
    }
    if(!syncDirectory(m_directory))return abandon(tr("The resource recovery files could not be synchronized. Earlier copies have been kept."));
    resources.append(QJsonObject{{"kind",kind},{"revision",revision},{"tokens",m_resourceTokens[kind]},
        {"state",state},{"ui",controls},{"blobs",blobs},{"captured",stamp()}});
    qint64 total=resourceBytes(resources)+stagedBytes(m_staged);
    for(const auto &value:m_records)total+=value.toObject()["bytes"].toVariant().toLongLong();
    if(total>m_policy.maximumBytes)return abandon(tr("This session exceeds the recovery storage limit (%1 MB). Earlier copies have been kept.").arg(m_policy.maximumBytes/(1024*1024)));
    if(!publish(m_records,resources,m_staged))return abandon(m_error);
    cleanFiles(m_directory,journalFiles(m_records,m_resources,m_staged));settleHandoffs();
    m_resourceSavedAt[kind]=m_clock.elapsed();m_resourceDuration[kind]=elapsed.nsecsElapsed()/1e6;
    m_error.clear();m_status=tr("Resource draft copied at %1 (%2 ms).").arg(QTime::currentTime().toString("HH:mm:ss")).arg(qRound(m_resourceDuration[kind]));
    emit changed();return true;
}

void SessionRecovery::rollbackResources(const QJsonArray &resources) {
    // Called only for editors opened by this restore. The preflight refuses
    // to replace any existing resource editor.
    QVariantList kinds;
    for(const auto &value:resources)kinds.append(value.toObject()["kind"].toInt());
    if(m_window)QMetaObject::invokeMethod(m_window,"closeRecoveredResourceUi",Q_ARG(QVariant,kinds));
    for(const auto &value:resources) {
        auto *model=m_resourceModels[value.toObject()["kind"].toInt()];
        model->cancelBrush();model->cancelBitmapBrush();model->cancelPipeBrush();model->cancelPattern();model->cancelGradient();
    }
}

bool SessionRecovery::restoreResources(const QJsonArray &resources,const QString &directory,QString &error) {
    if(resources.isEmpty())return true;
    if(!m_window || !m_resourceModels[0]) {error=tr("The resource editors are unavailable.");return false;}
    for(auto *model:m_resourceModels)if(model->hasDraft()) {
        error=tr("Save or cancel the open resource editor before restoring this session.");return false;
    }
    // Parse all native data in temporary models before opening any UI. These
    // copies never register with the resource factories or change paint picks.
    for(const auto &value:resources) {
        const auto item=value.toObject();ResourceModel staged(item["kind"].toInt());
        if(!staged.restoreDraft(item["state"].toObject(),directory,error))return false;
    }
    QJsonArray opened;QJsonObject dialogs;
    for(const auto &value:resources) {
        const auto item=value.toObject();auto *model=m_resourceModels[item["kind"].toInt()];
        if(!model->restoreDraft(item["state"].toObject(),directory,error)) {
            rollbackResources(opened);return false;
        }
        opened.append(item);
        const auto controls=item["ui"].toObject()["dialogs"].toObject();
        for(const auto &key:controls.keys())dialogs[key]=controls[key];
    }
    const QVariant state=QJsonObject{{"version",1},{"dialogs",dialogs}}.toVariantMap();QVariant result;
    const bool restored=QMetaObject::invokeMethod(m_window,"restoreResourceDraftUi",Q_RETURN_ARG(QVariant,result),Q_ARG(QVariant,state)) && result.toBool();
    if(!restored) {
        rollbackResources(opened);error=tr("The resource editor controls could not be restored. The earlier session has been kept.");
    }
    return restored;
}
