    Q_INVOKABLE bool canvasContextKey(int key, int modifiers, bool apply = true) {
        if (!hasImage() || busy() || filterActive() || textEditing() || oma_ts_edit_pending() || oma_pen_active()) return false;
        const auto mods = Qt::KeyboardModifiers(modifiers) & ~Qt::KeypadModifier;
        if (mods & Qt::GroupSwitchModifier) return false;
        if (!shortcutOwner(keySequenceName(key, modifiers), QString()).isEmpty()) return false;
        if (mods == Qt::ShiftModifier && key == Qt::Key_Underscore) key = Qt::Key_Minus;
        const bool brush = brushHasFlow() || tool() == OMA_TOOL_SMUDGE || tool() == OMA_TOOL_INK;
        int index = -1;
        if (mods == (Qt::ShiftModifier | Qt::AltModifier)) {
            // Explicit indices skip Subtract and Divide, which have no chord.
            const char letters[] = "NIKMBAGSDWOFHVJZLEXUTCY";
            const int indices[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,21,22,23,24};
            for (unsigned i=0;i<sizeof(indices)/sizeof(indices[0]);++i)
                if (key == letters[i]) { index=indices[i]; break; }
        } else if (mods == Qt::ShiftModifier && (key == Qt::Key_Plus || key == Qt::Key_Minus)) {
            const int current = brush ? brushBlendIndex() : oma_layer_get_blend_index(oma_layer_selected_id());
            index = qBound(0, current + (key == Qt::Key_Plus ? 1 : -1), oma_blend_mode_count()-1);
        }
        if (index < 0) return false;
        if (apply) { if (brush) setBrushBlendIndex(index); else oma_layers_blend(index); }
        return true;
    }

    // Text owns these chords before window actions (for example alignment
    // before Copy Merged). Ordinary fields retain Qt's editing/IME handling.
    Q_INVOKABLE bool textContextKey(int key, int modifiers, bool apply = true) {
        if (busy() || !textLayerSelected() || (tool() != OMA_TOOL_TEXT && !textEditing())) return false;
        auto mods = Qt::KeyboardModifiers(modifiers) & ~Qt::KeypadModifier;
        if (mods & Qt::GroupSwitchModifier) return false;
        if (key == Qt::Key_Less) { key = Qt::Key_Comma; mods |= Qt::ShiftModifier; }
        if (key == Qt::Key_Greater) { key = Qt::Key_Period; mods |= Qt::ShiftModifier; }
        const auto cs = Qt::ControlModifier | Qt::ShiftModifier;
        if (mods == cs) {
            int align = -1;
            if (key == Qt::Key_L) align = 0;
            if (key == Qt::Key_C) align = 2;
            if (key == Qt::Key_R) align = 1;
            if (key == Qt::Key_J) align = 3;
            if (align >= 0) { if (apply) setTextJustify(align); return true; }
            if (key == Qt::Key_Q) { if (apply) setTextLetterSpacing(0); return true; }
        }
        if ((mods == cs || mods == (cs | Qt::AltModifier)) && (key == Qt::Key_Comma || key == Qt::Key_Period)) {
            if (apply) setTextSize(qMax(1., textSize() + (key == Qt::Key_Comma ? -1 : 1) * ((mods & Qt::AltModifier) ? 10 : 2)));
            return true;
        }
        if (mods == (cs | Qt::AltModifier) && key == Qt::Key_A) { if (apply) setTextLineSpacing(0); return true; }
        if (mods == Qt::AltModifier || mods == (Qt::AltModifier | Qt::ControlModifier)) {
            const double step = (mods & Qt::ControlModifier) ? 10 : 2;
            if (key == Qt::Key_Up || key == Qt::Key_Down) {
                if (apply) setTextLineSpacing(textLineSpacing() + (key == Qt::Key_Up ? -step : step));
                return true;
            }
            if (key == Qt::Key_Left || key == Qt::Key_Right) {
                if (apply) setTextLetterSpacing(textLetterSpacing() + (key == Qt::Key_Left ? -1 : 1) * step * .01 * textSize());
                return true;
            }
        }
        return false;
    }
