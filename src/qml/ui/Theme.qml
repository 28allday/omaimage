pragma Singleton

import QtQuick
import Omaimage

// Surfaces and text keep the application palette. The accent follows the desktop.
QtObject {
    id: theme

    // ── Identity ────────────────────────────────────────────────────────────
    readonly property string appName: "OmaImage"

    // ── Colour ──────────────────────────────────────────────────────────────
    readonly property color windowBg: "#0B0E13"
    readonly property color panelBg: "#111722"
    readonly property color panelRaised: "#171E2A"
    readonly property color controlBg: "#1B2431"
    readonly property color border: "#293241"
    readonly property color borderStrong: "#3A4658"

    readonly property color textPrimary: "#E7EDF7"
    readonly property color textSecondary: "#A7B1C1"
    readonly property color textMuted: "#727E90"

    // DesktopTheme supplies the fallback when the desktop has no accent.
    readonly property color accent: DesktopTheme.accent
    readonly property color accentPressed: Qt.darker(accent, 1.35)
    readonly property color aiAccent: "#8B5CF6"
    readonly property color success: "#34D399"
    readonly property color warning: "#FBBF24"
    readonly property color danger: "#EF4444"

    // Text that stays legible on top of a filled accent control.
    // ⚠️ Derived, not fixed: an accent can be pale gold or deep violet and the
    // label on top has to stay legible on both. Rec.709 luminance of the
    // accent decides whether that text is near-black or near-white.
    readonly property color accentText:
        (0.2126 * accent.r + 0.7152 * accent.g + 0.0722 * accent.b) > 0.55 ? "#04121A" : "#F2F7FF"
    readonly property color aiAccentText: "#F5F3FF"

    // Derived interaction states. Every control derives from these rather
    // than inventing its own hover or pressed colour.
    function hovered(base) { return Qt.lighter(base, 1.06) }
    function pressedOn(base) { return Qt.darker(base, 1.08) }
    readonly property real disabledOpacity: 0.38
    readonly property color dropValid: accent
    readonly property color dropInvalid: danger

    // ── Canvas surfaces ─────────────────────────────────────────────────────
    // The pasteboard is the window ground: the document floats on the
    // darkest value in the system so its own pixels read true.
    readonly property color pasteboard: windowBg
    readonly property color rulerBg: panelBg
    readonly property color rulerTick: textMuted
    readonly property color rulerText: textSecondary
    // Translucent scrims laid over image content.
    readonly property color scrim: Qt.rgba(0, 0, 0, 0.55)
    readonly property color selectionFill: Qt.rgba(0.153, 0.761, 1.0, 0.12)

    // Levels/Curves channel tint (HistogramChannel: 1 R, 2 G, 3 B);
    // any other channel draws in the caller's neutral colour.
    readonly property color channelRed: "#E06C6C"
    readonly property color channelGreen: "#5FBF66"
    readonly property color channelBlue: "#6C8FE0"
    readonly property color channelRedFill: "#4A2A2E"
    readonly property color channelGreenFill: "#22402B"
    readonly property color channelBlueFill: "#26324F"
    function channelColor(ch, fallback) {
        return ch === 1 ? channelRed : ch === 2 ? channelGreen
             : ch === 3 ? channelBlue : fallback
    }
    function channelFill(ch, fallback) {
        return ch === 1 ? channelRedFill : ch === 2 ? channelGreenFill
             : ch === 3 ? channelBlueFill : fallback
    }

    // ── Spacing ─────────────────────────────────────────────────────────────
    // The brief's scale: 4, 8, 12, 16, 24. Named by step so call sites read
    // as intent rather than arithmetic.
    readonly property int s1: Math.round(4 * densityScale)
    readonly property int s2: Math.round(8 * densityScale)
    readonly property int s3: Math.round(12 * densityScale)
    readonly property int s4: Math.round(16 * densityScale)
    readonly property int s5: Math.round(24 * densityScale)

    // ── Radius ──────────────────────────────────────────────────────────────
    // Controls 3, menus and dialogs 4, major docks square.
    readonly property int rControl: 3
    readonly property int rMenu: 4
    readonly property int rPanel: 0

    // ── Lines ───────────────────────────────────────────────────────────────
    readonly property int hairline: 1
    readonly property int focusRing: 1
    readonly property int selectionRing: 2
    readonly property int activeUnderline: 2

    // ── Density ─────────────────────────────────────────────────────────────
    // compact (default) | normal | comfortable. Scales spacing and control
    // heights only — never type size.
    property string density: "compact"
    readonly property real densityScale: density === "comfortable" ? 1.25
                                       : density === "normal" ? 1.12
                                       : 1.0

    // ── Type ────────────────────────────────────────────────────────────────
    // Inter when installed, Noto Sans otherwise.
    readonly property string fontFamily: {
        const families = Qt.fontFamilies()
        if (families.indexOf("Inter") >= 0) return "Inter"
        if (families.indexOf("Noto Sans") >= 0) return "Noto Sans"
        return "sans-serif"
    }
    // Numeric readouts want tabular digits so values do not jitter.
    readonly property string monoFamily: {
        const families = Qt.fontFamilies()
        if (families.indexOf("Inter") >= 0) return "Inter"
        if (families.indexOf("Noto Sans Mono") >= 0) return "Noto Sans Mono"
        return "monospace"
    }

    readonly property int fsBase: 12
    readonly property int fsLabel: 11
    readonly property int fsControl: 12
    readonly property int fsHeading: 12
    readonly property int fsTitle: 15
    readonly property int fsRuler: 9
    readonly property int wHeading: Font.DemiBold
    readonly property int wNormal: Font.Normal

    // ── Control metrics ─────────────────────────────────────────────────────
    readonly property int hTitleBar: 30
    readonly property int hOptionsBar: 34
    readonly property int hDocTabs: 26
    readonly property int hStatusBar: 24
    readonly property int hRuler: 18
    readonly property int hControl: Math.round(24 * densityScale)
    readonly property int hRow: Math.round(22 * densityScale)
    readonly property int hLayerRow: Math.round(34 * densityScale)
    readonly property int hEffectRow: Math.round(24 * densityScale)
    readonly property int hTab: Math.round(32 * densityScale)
    readonly property int hDockHeader: Math.round(26 * densityScale)
    readonly property int szIcon: 16
    // The sharpest connected screen, read once here for every icon. An icon that asked its own
    // Screen held a set of connections to the screen object, and each one removed (a panel row,
    // a tab) was searched for among all of them.
    readonly property real iconPixelRatio: {
        let ratio = 1
        const screens = Qt.application.screens
        for (let i = 0; i < screens.length; ++i)
            ratio = Math.max(ratio, screens[i].devicePixelRatio)
        return ratio
    }
    readonly property int szIconHit: Math.round(24 * densityScale)
    readonly property int szToolCell: Math.round(26 * densityScale)
    readonly property int szThumb: 32
    readonly property int wToolDock: 38
    readonly property int wToolGrid: 26
    readonly property int wRightDock: 320
    readonly property int wSplitter: Math.round(8 * densityScale)
    readonly property int wScrollBar: 10
    readonly property int dragThreshold: 4

    // ── Motion ──────────────────────────────────────────────────────────────
    readonly property int dFast: 100
    readonly property int dNormal: 130
    readonly property int dSlow: 160
    readonly property int easing: Easing.OutCubic
    readonly property int tooltipDelay: 450
}
