#include "params.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "../psd/descriptor.h"

namespace oma::core::filters {

namespace {

using psd::Descriptor;
using psd::DescriptorValue;

Param number(const char *name, const char *label, double minimum, double maximum, double fallback, const char *key, ParamType type = kDouble) {
    return {name, label, type, minimum, maximum, fallback, key, {}, {}};
}
Param flag(const char *name, const char *label, bool fallback, const char *key) {
    return {name, label, kBool, 0, 1, fallback ? 1.0 : 0.0, key, {}, {}};
}
Param choice(const char *name, const char *label, int fallback, const char *key, std::vector<const char *> choices,
             std::vector<const char *> values) {
    const double last = double(choices.size()) - 1;
    return {name, label, kEnum, 0, last, double(fallback), key, std::move(choices), std::move(values)};
}

const std::map<std::string, std::vector<Param>> &table() {
    static const std::map<std::string, std::vector<Param>> params = {
        {"GsnB", {number("radius", "Radius", 0.1, 1000, 1, "Rds ")}},
        {"UnsM", {number("amount", "Amount", 1, 500, 50, "Amnt", kInt), number("radius", "Radius", 0.1, 1000, 1, "Rds "),
                  number("threshold", "Threshold", 0, 255, 0, "Thsh", kInt)}},
        {"HghP", {number("radius", "Radius", 0.1, 1000, 10, "Rds ")}},
        {"Mdn ", {number("radius", "Radius", 1, 500, 1, "Rds ", kInt)}},
        {"MtnB", {number("angle", "Angle", -90, 90, 0, "Angl", kInt), number("distance", "Distance", 1, 2000, 10, "Dstn", kInt)}},
        {"boxblur", {number("radius", "Radius", 1, 2000, 1, "Rds ")}},
        {"Mnm ", {number("radius", "Radius", 0.2, 500, 1, "Rds ")}},
        {"Mxm ", {number("radius", "Radius", 0.2, 500, 1, "Rds ")}},
        {"DstS", {number("radius", "Radius", 1, 500, 1, "Rds ", kInt), number("threshold", "Threshold", 0, 255, 0, "Thsh", kInt)}},
        {"Msc ", {number("cell-size", "Cell Size", 2, 200, 10, "ClSz", kInt)}},
        {"Crst", {number("cell-size", "Cell Size", 3, 300, 10, "ClSz", kInt)}},
        {"smartSharpen", {number("amount", "Amount", 1, 500, 100, "Amnt"),
                          number("radius", "Radius", .1, 64, 1, "Rds "),
                          number("noise-reduction", "Reduce Noise", 0, 100, 0, "noiseReduction"),
                          choice("remove", "Remove", 0, "blur", {"Gaussian Blur", "Lens Blur", "Motion Blur"},
                                 {"GsnB", "lensBlur", "MtnB"}),
                          number("angle", "Angle", -180, 180, 0, "Angl", kInt),
                          flag("more-accurate", "More Accurate", false, "moreAccurate")}},
        {"Dspl", {number("horizontal-scale", "Horizontal Scale", -999, 999, 10, "HrzS", kInt),
                  number("vertical-scale", "Vertical Scale", -999, 999, 10, "VrtS", kInt),
                  choice("map-fit", "Displacement Map", 0, "DspM", {"Stretch to Fit", "Tile"}, {"StrF", "Tile"}),
                  choice("edge", "Undefined Areas", 0, "UndA", {"Wrap Around", "Repeat Edge Pixels"}, {"WrpA", "RptE"})}},
        {"surfaceBlur", {number("radius", "Radius", 1, 100, 5, "Rds ", kInt), number("threshold", "Threshold", 2, 255, 15, "Thsh", kInt)}},
        {"Embs", {number("angle", "Angle", -360, 360, 135, "Angl", kInt), number("height", "Height", 1, 100, 3, "Hght", kInt),
                  number("amount", "Amount", 1, 500, 100, "Amnt", kInt)}},
        {"Ofst", {number("horizontal", "Horizontal", -30000, 30000, 0, "Hrzn", kInt), number("vertical", "Vertical", -30000, 30000, 0, "Vrtc", kInt),
                  {"undefined-areas", "Undefined Areas", kEnum, 0, 2, 0, "Fl  ", {"Set to Transparent", "Repeat Edge Pixels", "Wrap Around"},
                   {"Bckg", "Rpt ", "Wrp "}}}},
        {"BanW", {number("red", "Reds", -200, 300, 40, "Rd  ", kInt), number("yellow", "Yellows", -200, 300, 60, "Yllw", kInt),
                  number("green", "Greens", -200, 300, 40, "Grn ", kInt), number("cyan", "Cyans", -200, 300, 60, "Cyn ", kInt),
                  number("blue", "Blues", -200, 300, 20, "Bl  ", kInt), number("magenta", "Magentas", -200, 300, 80, "Mgnt", kInt),
                  flag("use-tint", "Tint", false, "useTint")}},
        {"BrgC", {number("brightness", "Brightness", -150, 150, 0, "Brgh", kInt), number("contrast", "Contrast", -50, 100, 0, "Cntr", kInt),
                  flag("legacy", "Use Legacy", false, "useLegacy")}},
        {"Exps", {number("exposure", "Exposure", -20, 20, 0, "Exps"), number("offset", "Offset", -0.5, 0.5, 0, "Ofst"),
                  number("gamma", "Gamma Correction", 0.01, 9.99, 1, "gammaCorrection")}},
        {"vibrance", {number("vibrance", "Vibrance", -100, 100, 0, "vibrance", kInt), number("saturation", "Saturation", -100, 100, 0, "Strt", kInt)}},
        {"Pstr", {number("levels", "Levels", 2, 255, 4, "Lvls", kInt)}},
        {"Thrs", {number("level", "Threshold Level", 1, 255, 128, "Lvl ", kInt)}},
        // The Filter menu's other filters (psmenu.cpp), with the reference editor’s dialog settings.
        {"Bokh", {number("radius", "Radius", 0, 100, 15, "BkIr", kInt),
                  choice("shape", "Iris Shape", 3, "BkIs", {"Triangle", "Square", "Pentagon", "Hexagon", "Heptagon", "Octagon"},
                         {"BKIt", "BKIs", "BKIp", "BKIx", "BKIh", "BKIo"}),
                  number("curvature", "Blade Curvature", 0, 100, 0, "BkIb", kInt), number("rotation", "Rotation", 0, 360, 0, "BkIa", kInt),
                  number("brightness", "Specular Brightness", 0, 100, 0, "BkSb", kInt),
                  number("threshold", "Specular Threshold", 0, 255, 255, "BkSt", kInt), number("noise", "Noise Amount", 0, 100, 0, "BkNa", kInt)}},
        {"RdlB", {number("amount", "Amount", 1, 100, 10, "Amnt", kInt),
                  choice("method", "Blur Method", 0, "BlrM", {"Spin", "Zoom"}, {"Spn ", "Zm  "}),
                  choice("quality", "Quality", 1, "BlrQ", {"Draft", "Good", "Best"}, {"Drft", "Gd  ", "Bst "}),
                  number("center-x", "Blur Center Horizontal", 0, 100, 50, "Hrzn"), number("center-y", "Blur Center Vertical", 0, 100, 50, "Vrtc")}},
        {"SmrB", {number("radius", "Radius", 0.1, 100, 3, "Rds "), number("threshold", "Threshold", 0.1, 100, 25, "Thsh"),
                  choice("quality", "Quality", 0, "SmBQ", {"Low", "Medium", "High"}, {"SBQL", "SBQM", "SBQH"}),
                  choice("mode", "Mode", 0, "SmBM", {"Normal", "Edge Only", "Overlay Edge"}, {"SBMN", "SBME", "SBMO"})}},
        {"Plr ", {choice("conversion", "Conversion", 0, "Cnvr", {"Rectangular to Polar", "Polar to Rectangular"}, {"RctP", "PlrR"})}},
        {"Rple", {number("amount", "Amount", -999, 999, 100, "Amnt", kInt),
                  choice("size", "Size", 1, "RplS", {"Small", "Medium", "Large"}, {"Smll", "Mdm ", "Lrg "})}},
        {"Sphr", {number("amount", "Amount", -100, 100, 100, "Amnt", kInt),
                  choice("mode", "Mode", 0, "SphM", {"Normal", "Horizontal Only", "Vertical Only"}, {"Nrml", "HrzO", "VrtO"})}},
        {"Twrl", {number("angle", "Angle", -999, 999, 50, "Angl", kInt)}},
        {"Pnch", {number("amount", "Amount", -100, 100, 50, "Amnt", kInt)}},
        {"Wave", {choice("type", "Type", 0, "Wvtp", {"Sine", "Triangle", "Square"}, {"WvSn", "WvTr", "WvSq"}),
                  number("generators", "Number of Generators", 1, 999, 5, "NmbG", kInt),
                  number("wavelength-min", "Wavelength Min.", 1, 998, 10, "WLMn", kInt),
                  number("wavelength-max", "Wavelength Max.", 2, 999, 120, "WLMx", kInt),
                  number("amplitude-min", "Amplitude Min.", 1, 998, 5, "AmMn", kInt),
                  number("amplitude-max", "Amplitude Max.", 2, 999, 35, "AmMx", kInt),
                  number("scale-x", "Scale Horiz.", 1, 100, 100, "SclH", kInt), number("scale-y", "Scale Vert.", 1, 100, 100, "SclV", kInt),
                  choice("undefined-areas", "Undefined Areas", 1, "UndA", {"Wrap Around", "Repeat Edge Pixels"}, {"WrpA", "RptE"})}},
        {"AdNs", {number("amount", "Amount", 0.1, 400, 12.5, "Nose"),
                  choice("distribution", "Distribution", 1, "Dstr", {"Uniform", "Gaussian"}, {"Unfr", "Gsn "}),
                  flag("monochromatic", "Monochromatic", false, "Mnch")}},
        {"denoise", {number("strength", "Strength", 0, 10, 6, "Strn", kInt), number("preserve", "Preserve Details", 0, 100, 60, "PrsD", kInt),
                     number("colour", "Reduce Color Noise", 0, 100, 45, "ClNs", kInt), number("sharpen", "Sharpen Details", 0, 100, 25, "Shrp", kInt),
                     flag("jpeg", "Remove JPEG Artifact", false, "removeJPEGArtifact")}},
        {"ClrH", {number("radius", "Max. Radius", 4, 127, 8, "Rds ", kInt), number("angle-1", "Channel 1", -360, 360, 108, "Ang1", kInt),
                  number("angle-2", "Channel 2", -360, 360, 162, "Ang2", kInt), number("angle-3", "Channel 3", -360, 360, 90, "Ang3", kInt),
                  number("angle-4", "Channel 4", -360, 360, 45, "Ang4", kInt)}},
        {"LnsF", {number("brightness", "Brightness", 10, 300, 100, "Brgh", kInt),
                  choice("lens", "Lens Type", 0, "Lns ", {"50-300mm Zoom", "35mm Prime", "105mm Prime", "Movie Prime"}, {"Zm  ", "Nkn ", "Nkn1", "PnVs"}),
                  number("center-x", "Flare Center Horizontal", 0, 100, 50, "Hrzn"), number("center-y", "Flare Center Vertical", 0, 100, 50, "Vrtc")}},
        {"oilPaint", {number("stylization", "Stylization", 0.1, 10, 2.3, "stylization"), number("cleanliness", "Cleanliness", 0, 10, 2.3, "cleanliness"),
                      number("scale", "Scale", 0.1, 10, 1, "brushScale"), number("bristle", "Bristle Detail", 0, 10, 2, "microBrush"),
                      flag("lighting", "Lighting", true, "lightingOn"), number("angle", "Angle", -180, 180, -60, "lightDirection", kInt),
                      number("shine", "Shine", 0, 10, 1.3, "specularity")}},
        {"Wnd ", {choice("method", "Method", 0, "WndM", {"Wind", "Blast", "Stagger"}, {"Wnd ", "Blst", "Stgr"}),
                  choice("direction", "Direction", 0, "Drct", {"From the Right", "From the Left"}, {"Rght", "Left"})}},
        {"Dntr", {choice("eliminate", "Eliminate", 0, "IntE", {"Odd Fields", "Even Fields"}, {"ElmO", "ElmE"}),
                  choice("create", "Create New Fields by", 1, "IntC", {"Duplication", "Interpolation"}, {"CrtD", "CrtI"})}},
        {"Clds", {}},
    };
    return params;
}

DescriptorValue *find(Descriptor &d, const char *key) {
    for (auto &[k, v] : d.items)
        if (k == key) return &v;
    return nullptr;
}

}  // namespace

const std::vector<Param> &paramsFor(const std::string &classId) {
    static const std::vector<Param> none;
    const auto &t = table();
    const auto it = t.find(classId);
    return it == t.end() ? none : it->second;
}

double readParam(const psd::Descriptor &filter, const Param &param) {
    if (param.type == kBool) return filter.boolean(param.key, param.fallback != 0) ? 1 : 0;
    if (param.type == kEnum) {
        const std::string value = filter.enumValue(param.key);
        for (std::size_t i = 0; i < param.values.size(); ++i)
            if (value == param.values[i]) return double(i);
        return param.fallback;
    }
    return filter.number(param.key, param.fallback);
}

void writeParam(psd::Descriptor &filter, const Param &param, double value) {
    value = std::clamp(value, param.minimum, param.maximum);
    if (param.type == kInt || param.type == kEnum) value = std::round(value);
    DescriptorValue *v = find(filter, param.key);
    if (!v) {
        DescriptorValue made;
        made.kind = param.type == kBool ? DescriptorValue::Boolean : param.type == kInt ? DescriptorValue::Integer : DescriptorValue::Double;
        if (filter.classId == "smartSharpen") {
            if (made.kind == DescriptorValue::Double && param.type != kEnum) {
                made.kind = DescriptorValue::Unit;
                made.unit = std::string(param.key) == "Rds " ? "#Pxl" : "#Prc";
            }
            if (param.type == kEnum) made.unit = "blurType";
        } else if (filter.classId == "AdNs" && std::string(param.key) == "Nose") {
            made.kind = DescriptorValue::Unit;
            made.unit = "#Prc";
        }
        filter.items.emplace_back(param.key, std::move(made));
        v = &filter.items.back().second;
    }
    switch (param.type) {
    case kBool:
        v->kind = DescriptorValue::Boolean;
        v->flag = value != 0;
        break;
    case kEnum:
        if (std::size_t(value) < param.values.size()) {
            v->kind = DescriptorValue::Enum;
            v->text = param.values[std::size_t(value)];
            // A new one's type is its key, as the reference editor’s are (Add Noise: Dstr, type Dstr); without
            // a type the descriptor cannot be read back.
            if (v->unit.empty()) v->unit = param.key;
        }
        break;
    default:
        // The stored kind stays: a unit keeps its unit, an integer stays one.
        // Both fields: number() reads the number, the writer the integer.
        if (v->kind == DescriptorValue::Integer || v->kind == DescriptorValue::LargeInteger) {
            v->integer = int64_t(std::llround(value));
            v->number = double(v->integer);
        } else {
            v->number = value;
        }
        break;
    }
}

}  // namespace oma::core::filters
