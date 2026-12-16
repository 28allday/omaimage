    QVariantMap textIdentity(int layer) const {
        int indexes[128];const int depth=oma_layer_index_path(layer,indexes,128);
        if(depth<1 || !oma_text_is(layer))return {};
        const char *native=oma_text_get(layer);if(!native)return {};
        const QByteArray utf8(native);const QString text=QString::fromUtf8(utf8);
        if(text.size()>16*1024*1024 || text.toUtf8()!=utf8)return {};
        QVariantList path;for(int i=0;i<depth;++i)path.append(indexes[i]);
        return {{"document",oma_docs_id(oma_docs_current())},{"path",path},
            {"length",text.size()},{"sha256",QString::fromLatin1(QCryptographicHash::hash(utf8,QCryptographicHash::Sha256).toHex())},
            {"epoch",textEditEpoch()},{"revision",QString::number(oma_docs_revision(oma_docs_current()))}};
    }
    Q_INVOKABLE QVariantMap textRecoveryIdentity() const {
        if(!m_textEditing || m_textEditId!=oma_layer_selected_id() || m_textEditId!=oma_text_edit_hidden())return {};
        const auto state=textIdentity(m_textEditId);
        return QString::fromUtf8(oma_text_get(m_textEditId))==m_textString ? state : QVariantMap{};
    }
    int textRecoveryTarget(const QVariantMap &state) const {
        const auto object=QJsonObject::fromVariantMap(state);
        const auto path=object["path"].toArray();int indexes[128];
        if(object.size()!=6 || !object["document"].isDouble() || object["document"].toInt(-1)!=oma_docs_id(oma_docs_current()) ||
           !object["path"].isArray() || path.isEmpty() || path.size()>128 || !object["length"].isDouble() ||
           object["length"].toDouble()!=object["length"].toInt(-1) || object["length"].toInt(-1)<0 || object["length"].toInt()>16*1024*1024 ||
           !QRegularExpression("^[0-9a-f]{64}$").match(object["sha256"].toString()).hasMatch() ||
           !QRegularExpression("^[0-9]{1,20}$").match(object["epoch"].toString()).hasMatch() ||
           !QRegularExpression("^[0-9]{1,20}$").match(object["revision"].toString()).hasMatch())return -1;
        for(int i=0;i<path.size();++i) {
            if(!path[i].isDouble() || path[i].toDouble()!=path[i].toInt(-1) || path[i].toInt(-1)<0)return -1;
            indexes[i]=path[i].toInt();
        }
        const int layer=oma_layer_from_index_path(indexes,path.size());const auto actual=textIdentity(layer);
        if(actual.isEmpty() || actual["sha256"]!=state["sha256"] || actual["length"]!=state["length"])return -1;
        return layer;
    }
    Q_INVOKABLE bool textRecoveryMatches(const QVariantMap &state) const {return textRecoveryTarget(state)>=0;}
    Q_INVOKABLE QString textRecoveryContent(const QVariantMap &state) const {
        const int layer=textRecoveryTarget(state);return layer>=0 ? QString::fromUtf8(oma_text_get(layer)) : QString{};
    }
    Q_INVOKABLE bool textRecoveryResume(const QVariantMap &state) {
        if(m_textEditing || busy() || oma_pen_active() || oma_ts_edit_pending() || filterActive() || oma_style_active() ||
           QGuiApplication::mouseButtons()!=Qt::NoButton)return false;
        const int layer=textRecoveryTarget(state);if(layer<0)return false;
        setTool(OMA_TOOL_TEXT);if(oma_layer_select(layer))return false;
        m_textString=QString::fromUtf8(oma_text_get(layer));
        beginTextEdit(layer,true);emit textChanged();return m_textEditing;
    }
