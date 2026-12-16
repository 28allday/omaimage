// File > Open as Layers: a file opened as usual, its layers then moved into another open document
// as one undo step, and the opened one closed again. The layers keep their places, offsets, masks,
// groups and settings; what the canvas does not cover stays with them, as PSD keeps it when
// layers are dragged between documents.

namespace bridge {

inline bool sameEncoding(const std::shared_ptr<const ColourEncoding> &a, const std::shared_ptr<const ColourEncoding> &b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return a->isLinear() == b->isLinear() && a->isSrgb() == b->isSrgb() && a->profile() == b->profile();
}

// The layer as it goes over. Another encoding: plain pixels are converted through working light;
// what keeps colours in its settings (effects, type, adjustments, fills, Smart Objects) cannot be
// yet, and stops the import. Layer comp states stay with the comps of the document they came from.
inline LayerPtr carriedLayer(const LayerPtr &layer, const ColourEncoding &from, const ColourEncoding &to, bool convert, bool &ok) {
    auto copy = std::make_shared<Layer>(*layer);
    copy->comps = nullptr;
    for (auto &child : copy->children) {
        child = carriedLayer(child, from, to, convert, ok);
        if (!ok) return nullptr;
    }
    if (!convert || copy->isGroup) return copy;
    if (copy->effects || copy->text || copy->isAdjustment || copy->smart || copy->effectShape || copy->alphaIsShape) {
        ok = false;
        return nullptr;
    }
    const int w = copy->pixels.width(), h = copy->pixels.height();
    if (w > 0 && h > 0) {
        std::vector<float> rgba(std::size_t(w) * 4);
        Surface converted(w, h);
        for (int y = 0; y < h; ++y) {
            copy->pixels.read({0, y, w, 1}, rgba.data());
            from.toLinear(rgba.data(), std::size_t(w));
            to.fromLinear(rgba.data(), std::size_t(w));
            converted.write({0, y, w, 1}, rgba.data());
        }
        copy->pixels = std::move(converted);
    }
    return copy;
}

// The other document's pattern tiles that the layers' fills and effects may name: its blocks
// joined to this one's, each block once.
inline void carryPatterns(const DocumentState &from, DocumentState &to) {
    std::vector<const std::vector<uint8_t> *> blocks;
    if (from.patterns && !from.patterns->empty()) blocks.push_back(from.patterns.get());
    if (from.psd)
        for (const auto &g : from.psd->globals)
            if ((g.key == "Patt" || g.key == "Pat2" || g.key == "Pat3") && !g.data.empty()) blocks.push_back(&g.data);
    if (blocks.empty()) return;
    auto joined = std::make_shared<std::vector<uint8_t>>(to.patterns ? *to.patterns : std::vector<uint8_t>{});
    const auto holds = [](const std::vector<uint8_t> &in, const std::vector<uint8_t> &block) {
        return std::search(in.begin(), in.end(), block.begin(), block.end()) != in.end();
    };
    bool added = false;
    for (const auto *block : blocks) {
        bool already = holds(*joined, *block);
        if (!already && to.psd)
            for (const auto &g : to.psd->globals)
                if ((g.key == "Patt" || g.key == "Pat2" || g.key == "Pat3") && holds(g.data, *block)) already = true;
        if (already) continue;
        joined->insert(joined->end(), block->begin(), block->end());
        added = true;
    }
    if (added) to.patterns = std::move(joined);
}

}  // namespace

extern "C" {

// Moves every layer of the document at from into the one at into (one "Open as Layers" step,
// above its selected layer), closes from and selects into. 0 ok.
int oma_core_import_layers(int from, int into);
#if BRIDGE_HERE
int oma_core_import_layers(int from, int into) {
    Engine &e = engine();
    Document *source = docAt(from), *target = docAt(into);
    if (!source || !target || from == into) return 1;
    // The editor opened a temporary last document solely for this import.
    // Keep it private while dispatching window events during colour conversion
    // and composition. Failure (including an exception) leaves the old tab up.
    std::unique_ptr<Document> temporary;
    if (OpenWork::importingLayers() && from == int(e.documents.size()) - 1) {
        temporary = std::move(e.documents.back());
        e.documents.pop_back();
        e.current = into;
    }
    const auto finish = [&](int rc) {
        if (!temporary) {
            const int keep = target->id();
            forgetDocumentFilters(*source);
            e.documents.erase(e.documents.begin() + from);
            for (std::size_t i = 0; i < e.documents.size(); ++i)
                if (e.documents[i]->id() == keep) e.current = int(i);
        } else if (rc) return rc;
        notifyWhole();
        if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
        return rc;
    };
    const DocumentState &s = source->state();
    DocumentState next = target->state();
    std::vector<LayerPtr> layers;
    for (const LayerPtr &l : s.layers)
        if (!l->derived) layers.push_back(l);
    if (layers.empty()) {
        refuse("The file has no layers to add.");
        return finish(1);
    }
    const bool convert = !sameEncoding(s.encoding, next.encoding);
    if (convert && (!s.encoding || !next.encoding)) return finish(1);
    bool ok = true;
    const auto carry = [&] {
        for (auto &l : layers) {
            l = carriedLayer(l, *s.encoding, *next.encoding, convert, ok);
            if (!ok) break;
        }
    };
    if (convert) OpenWork::run(OpenWork::Colour, carry);
    else carry();
    if (!ok) {
        refuse("These layers keep colours in another colour profile than this image's. Convert either image to the other's profile first.");
        return finish(1);
    }
    // Type is laid out in this document's superscript, subscript and small capital proportions.
    double proportions[5];
    documentTypeSettings(next, proportions);
    for (auto &l : layers)
        if (!adoptProportions(l, next, proportions)) {
            refuse("The type in these layers cannot be drawn in this image.");
            return finish(1);
        }
    // Above the selected layer, in the file's order.
    int parent = -1, index = 0;
    if (!next.selected.empty() && ownerList(next, next.selected.front(), &index)) parent = parentOf(next, next.selected.front());
    next.selected.clear();
    for (std::size_t i = 0; i < layers.size(); ++i) {
        next.selected.push_back(layers[i]->id);
        insertLayer(next, layers[i], parent, index + int(i));
    }
    // What the layers refer to: their Smart Objects' sources, their fills' and effects' patterns.
    if (s.smartSources && !s.smartSources->empty()) {
        auto sources = std::make_shared<SmartSources>(next.smartSources ? *next.smartSources : SmartSources{});
        for (const auto &src : *s.smartSources)
            if (std::none_of(sources->begin(), sources->end(), [&](const auto &have) { return have->id == src->id; })) sources->push_back(src);
        next.smartSources = std::move(sources);
    }
    carryPatterns(s, next);
    target->commit("Open as Layers", std::move(next));
    return finish(0);
}
#endif

}  // extern "C"
