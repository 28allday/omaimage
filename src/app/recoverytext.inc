namespace {
bool textInteger(const QJsonValue &value,int low,int high) {
    return value.isDouble() && value.toDouble()==value.toInt(-1) && value.toInt(-1)>=low && value.toInt(-1)<=high;
}
bool validTextState(const QJsonObject &state,int document,const QString &revision) {
    const auto native=state["native"].toObject(),caret=state["caret"].toObject();
    const int length=native["length"].toInt(-1);
    const auto digits=QRegularExpression(QStringLiteral("^[0-9]{1,20}$"));
    const int version=state["version"].toInt();
    const QStringList expected=version==2?QStringList{"caret","focused","input","native","typing","version"}:QStringList{"caret","focused","input","native","version"};
    if(state.keys()!=expected || (version!=1 && version!=2) || (version==2 && (!state["typing"].isObject() || !Typography::validTypingState(state["typing"].toObject().toVariantMap()))) || !state["focused"].isBool() ||
       native.keys()!=QStringList{"document","epoch","length","path","revision","sha256"} ||
       !textInteger(native["document"],0,INT_MAX) || native["document"].toInt()!=document || native["revision"].toString()!=revision ||
       !digits.match(revision).hasMatch() || !digits.match(native["epoch"].toString()).hasMatch() ||
       !textInteger(native["length"],0,16*1024*1024) || !digestText.match(native["sha256"].toString()).hasMatch() ||
       !native["path"].isArray() || native["path"].toArray().isEmpty() || native["path"].toArray().size()>128 ||
       caret.keys()!=QStringList{"cursor","end","start"} || !textInteger(caret["cursor"],0,length) || !textInteger(caret["start"],0,length) ||
       !textInteger(caret["end"],caret["start"].toInt(),length) || (caret["cursor"]!=caret["start"] && caret["cursor"]!=caret["end"]) ||
       QJsonDocument(state).toJson(QJsonDocument::Compact).size()>128*1024)return false;
    for(const auto &index:native["path"].toArray())if(!textInteger(index,0,INT_MAX))return false;
    if(state["input"].isNull())return true;
    const auto input=state["input"].toObject();
    static const QSet<QString> keys{"textContentInput","textBarSize/valueInput","textBarWidth/valueInput","textBarHeight/valueInput",
        "textPanelSize/valueInput","textPanelTracking/valueInput","textPanelLeading/valueInput","textPanelWidth/valueInput","textPanelHeight/valueInput","textPanelBaseline/valueInput","textPanelIndent/valueInput"};
    const int size=input["text"].toString().size();
    return state["focused"].toBool() && input.keys()==QStringList{"cancelled","cursor","edited","end","key","start","text"} &&
        keys.contains(input["key"].toString()) && input["text"].isString() && size<=16384 &&
        input["edited"].isBool() && input["cancelled"].isBool() && textInteger(input["cursor"],0,size) && textInteger(input["start"],0,size) &&
        textInteger(input["end"],input["start"].toInt(),size) && (input["cursor"]==input["start"] || input["cursor"]==input["end"]);
}
}

QString SessionRecovery::textEpoch() const {
    QVariant result;
    return m_window && QMetaObject::invokeMethod(m_window,"textRecoveryEpoch",Q_RETURN_ARG(QVariant,result)) ? result.toString() : QString{};
}
QJsonObject SessionRecovery::textUi(int index,QString &error) const {
    error.clear();if(oma_text_edit_hidden()<0 || index!=oma_docs_current())return {};
    QVariant result;
    if(!m_window || !QMetaObject::invokeMethod(m_window,"textRecoveryState",Q_RETURN_ARG(QVariant,result))) {
        error=tr("The unfinished text controls could not be copied.");return {};
    }
    if(result.canConvert<QJSValue>())result=result.value<QJSValue>().toVariant();
    const auto state=QJsonObject::fromVariantMap(result.toMap());
    if(!validTextState(state,oma_docs_id(index),QString::number(oma_docs_revision(index)))) {
        error=tr("Finish the current text composition or pointer interaction before copying text controls.");return {};
    }
    return state;
}
QJsonObject SessionRecovery::currentTextRecord(QJsonObject record) const {
    if(record.contains("text") && (record["id"].toInt()!=oma_docs_id(oma_docs_current()) ||
       record["text"].toObject()["native"].toObject()["epoch"].toString()!=textEpoch()))record.remove("text");
    return record;
}
bool SessionRecovery::restoreText(const QJsonObject &state,QString &error) {
    if(state.isEmpty())return true;
    QVariant result;
    if(m_window && QMetaObject::invokeMethod(m_window,"restoreTextRecovery",Q_RETURN_ARG(QVariant,result),Q_ARG(QVariant,state.toVariantMap())) && result.toBool())return true;
    error=tr("The unfinished text controls could not be restored. The earlier session has been kept.");return false;
}
void SessionRecovery::rollbackText() {
    if(m_window)QMetaObject::invokeMethod(m_window,"closeTextRecovery");
}
