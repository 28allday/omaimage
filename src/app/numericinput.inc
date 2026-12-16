    // Two digits within 750 ms form one percentage; 0 alone means 100%,
    // 00 means 0%. Context and selection changes start a new entry.
    QElapsedTimer m_numberTime;
    QString m_numberContext;
    int m_numberFirst = -1;
    Q_INVOKABLE void resetNumericEntry() { m_numberFirst = -1; }
    Q_INVOKABLE void numericToolValue(int digit, bool shift) {
        if (digit < 0 || digit > 9 || !hasImage() || busy() || filterActive() || textEditing() ||
            oma_ts_edit_pending() || oma_pen_active()) return;
        enum Target { Opacity, Flow, Layer, Exposure, Rate } target = Layer;
        if (brushHasFlow()) target = (shift != (tool()==OMA_TOOL_AIRBRUSH)) ? Flow : Opacity;
        else if (tool()==OMA_TOOL_DODGEBURN) target = Exposure;
        else if (tool()==OMA_TOOL_CONVOLVE) target = Rate;
        else if (tool()==OMA_TOOL_INK || tool()==OMA_TOOL_SMUDGE || tool()==OMA_TOOL_GRADIENT || tool()==OMA_TOOL_BUCKET) target = Opacity;
        if (shift && target!=Flow && tool()!=OMA_TOOL_AIRBRUSH) return;
        QString context=QString::number(oma_docs_id(oma_docs_current()))+":"+QString::number(tool())+":"+QString::number(target);
        if (target==Layer) for(int i=0;i<oma_layers_selected_count();++i) context+=":"+QString::number(oma_layers_selected_at(i));
        const bool second=m_numberFirst>=0 && m_numberContext==context && m_numberTime.isValid() && m_numberTime.elapsed()<750;
        const int value=second ? m_numberFirst*10+digit : (digit ? digit*10 : 100);
        m_numberFirst=second ? -1 : digit; m_numberContext=context; m_numberTime.restart();
        switch(target) {
        case Opacity: setBrushOpacity(value/100.); break;
        case Flow: setBrushFlow(value/100.); break;
        case Exposure: setDodgeExposure(value); break;
        case Rate: setConvolveRate(value); break;
        case Layer:
            oma_layers_set_opacity(value/100., second); emit docsChanged(); break;
        }
    }
