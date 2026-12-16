// Recovery snapshots: a private PSD of a document as it is now, written without touching the
// document, and reopened as an unsaved copy. Included by bridge_core.cpp after bridge_text.inc.
//
// A snapshot taken during a text edit holds the edited layer as it shows to the user, with the
// layer as it was before the edit in a private block ("omTc"), so the resumed edit can still be
// cancelled. The active selection travels as a channel that the reopened copy takes back.

namespace bridge {

const char kRecoverySelection[] = "OmaImage recovery selection";
const char kRecoveryFill[] = "omFi";   // exact Fill between PSD byte levels, private to recovery
const char kEditCapsule[] = "omTc";

// A file in dir that did not exist, created for us alone; empty on failure.
inline std::string privateFile(const std::string &dir) {
    std::string pattern = (dir.empty() ? std::string(".") : dir) + "/.omaimage-recovery-XXXXXX";
    std::vector<char> name(pattern.begin(), pattern.end());
    name.push_back(0);
    const int fd = mkstemp(name.data());
    if (fd < 0) return {};
    close(fd);
    return name.data();
}
inline std::string directoryOf(const std::string &path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash ? slash : 1);
}
inline bool readFile(const std::string &path, std::vector<uint8_t> *out) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    uint8_t buffer[65536];
    std::size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) out->insert(out->end(), buffer, buffer + n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}
inline bool writeFile(const std::string &path, const std::vector<uint8_t> &bytes) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return std::fclose(f) == 0 && ok;
}

// The layer as it was before an edit, as a one-layer PSD; "none" when the edit added it (four
// bytes: blocks are padded to four).
inline bool editCapsule(const DocumentState &start, int id, const std::string &dir, std::vector<uint8_t> *out) {
    const Layer *before = findLayer(start, id);
    if (!before) {
        *out = {'n', 'o', 'n', 'e'};
        return true;
    }
    DocumentState one = start;
    one.layers = {std::make_shared<Layer>(*before)};
    one.selected.clear();
    one.selection.reset();
    one.channels.clear();
    one.comps.reset();
    const std::string file = privateFile(dir);
    if (file.empty()) return false;
    std::string error;
    const bool ok = writePsd(one, file, false, &error) && readFile(file, out) && out->size() <= 60u * 1024 * 1024;
    std::remove(file.c_str());
    return ok;
}
// The layer a capsule holds, with id; null for "none". False when it cannot be read.
inline bool openCapsule(const std::vector<uint8_t> &bytes, int id, const std::string &dir, std::shared_ptr<const Layer> *out) {
    if (bytes == std::vector<uint8_t>{'n', 'o', 'n', 'e'}) {
        out->reset();
        return true;
    }
    const std::string file = privateFile(dir);
    if (file.empty()) return false;
    DocumentState one;
    double resolution = 72;
    std::string error;
    Engine &e = engine();
    const bool ok = writeFile(file, bytes) && importPsd(file, one, &resolution, [&] { return e.nextItemId++; }, &error) &&
                    one.layers.size() == 1;
    std::remove(file.c_str());
    if (!ok) return false;
    auto layer = std::make_shared<Layer>(*one.layers.front());
    layer->id = id;
    *out = std::move(layer);
    return true;
}

// Work a snapshot cannot hold yet: a live stroke or drag, a filter being previewed, an open dialog, or (unless the caller
// keeps its controls) the text editor's hidden layer.
// An open filter session's document as it was when the session opened (bridge_filters.inc).
std::shared_ptr<const DocumentState> pendingFilterStart(const Document &d);

inline bool checkpointBlocked(const Document &d, bool allowText, bool allowEdits) {
    // An open filter is carried beside the snapshot when edits are (the interface's capsule).
    if (strokeActive() || (!allowEdits && pendingFilterStart(d))) return true;
    if (allowEdits) {
        const int kind = oma_ts_pending_kind();
        if (kind != OMA_TS_PENDING_NONE && kind != OMA_TS_PENDING_CROP && kind != OMA_TS_PENDING_TRANSFORM && kind != OMA_TS_PENDING_POLYGON &&
            kind != OMA_TS_PENDING_FOREGROUND)
            return true;
    } else if (oma_ts_edit_pending() || oma_style_active()) {
        return true;
    }
    const HiddenText &h = hiddenText();
    return !allowText && h.document == d.id() && h.layer >= 0;
}

inline int checkpoint(int index, const char *path, char *message, int size, bool allowText, bool allowEdits) {
    const auto say = [&](const char *text) {
        if (message && size > 0) g_strlcpy(message, text, std::size_t(size));
    };
    say("");
    Document *d = docAt(index);
    if (!d || !path || path[0] != '/') {
        say("The recovery snapshot needs an absolute path.");
        return 1;
    }
    if (checkpointBlocked(*d, allowText, allowEdits)) {
        say("Finish the current edit before taking a recovery snapshot.");
        return 1;
    }
    // Created here, never replaced: a wrong path cannot overwrite artwork or an older snapshot.
    const int fd = open(path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) {
        say("The recovery snapshot could not be written: the file exists or the folder cannot be written.");
        return 1;
    }
    close(fd);
    // A pending transform is drawn into the document while it waits: the snapshot keeps what was
    // there before it, and the interface records the transform itself beside it.
    // So is an open filter's preview: the snapshot keeps the document from before it.
    const auto transformStart = pendingTransformStart(*d);
    const auto filterStart = transformStart ? nullptr : pendingFilterStart(*d);
    DocumentState snap = transformStart ? *transformStart : filterStart ? *filterStart : d->state();
    bool ok = true;
    // The text editor's layer as the user sees it, with the edit's starting point for Cancel.
    const HiddenText &h = hiddenText();
    if (h.document == d->id() && h.layer >= 0)
        editLayer(snap, h.layer, [&](Layer &l) { l.fill = h.fill; });
    const TextEdit &edit = textEdit();
    std::map<int, std::vector<std::pair<std::string, std::vector<uint8_t>>>> blocks;
    forEachLayer(snap, [&](const Layer &l) {
        if (l.derived || l.fill == std::round(l.fill * 255) / 255.) return;
        uint64_t bits;
        std::memcpy(&bits, &l.fill, sizeof bits);
        bits = GUINT64_TO_BE(bits);
        std::vector<uint8_t> value(sizeof bits);
        std::memcpy(value.data(), &bits, sizeof bits);
        blocks[l.id].push_back({kRecoveryFill, std::move(value)});
    });
    if (edit.document == d->id() && edit.layer >= 0 && d->actionStart()) {
        std::vector<uint8_t> capsule;
        ok = findLayer(snap, edit.layer) && editCapsule(*d->actionStart(), edit.layer, directoryOf(path), &capsule);
        if (ok) blocks[edit.layer].push_back({kEditCapsule, std::move(capsule)});
    }
    if (ok && snap.selection) {
        auto channel = std::make_shared<SavedChannel>();
        channel->id = -1;
        channel->name = kRecoverySelection;
        channel->pixels = snap.selection;
        snap.channels.push_back(std::move(channel));
    }
    std::string error;
    PsdWriteOptions options;
    options.big = hasExtension(path, ".psb");
    options.layerBlocks = &blocks;
    ok = ok && writePsd(snap, path, options, &error);
    if (!ok) {
        std::remove(path);
        say(error.empty() ? "The recovery snapshot could not be written." : error.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

// The resumed edit of a recovered text layer: Cancel goes back to the layer the snapshot kept.
inline bool resumeRecoveredEdit(Document &d, int id, bool *added) {
    auto found = d.recoveredEdits.find(id);
    if (found == d.recoveredEdits.end()) return false;
    const std::shared_ptr<const Layer> before = found->second;
    d.recoveredEdits.erase(found);
    const auto now = d.snapshot();
    DocumentState start = *now;
    if (before) {
        if (!editLayer(start, id, [&](Layer &l) { l = *before; })) return false;
    } else if (!detachLayer(start, id)) {
        return false;
    } else {
        start.selected.erase(std::remove(start.selected.begin(), start.selected.end(), id), start.selected.end());
    }
    d.replaceQuietly(std::move(start));
    d.beginAction(before ? "Edit Text" : "Add Text");
    d.restoreQuietly(now);
    if (added) *added = !before;
    return true;
}

extern "C" {

int oma_docs_checkpoint(int index, const char *path, char *message, int size);
#if BRIDGE_HERE
int oma_docs_checkpoint(int index, const char *path, char *message, int size) { return checkpoint(index, path, message, size, false, false); }
#endif
int oma_docs_checkpoint_text(int index, const char *path, char *message, int size);
#if BRIDGE_HERE
int oma_docs_checkpoint_text(int index, const char *path, char *message, int size) { return checkpoint(index, path, message, size, true, false); }
#endif
int oma_docs_checkpoint_edits(int index, const char *path, char *message, int size);
#if BRIDGE_HERE
int oma_docs_checkpoint_edits(int index, const char *path, char *message, int size) { return checkpoint(index, path, message, size, true, true); }
#endif

int oma_doc_open_recovery(const char *snapshot, const char *originalPath);
#if BRIDGE_HERE
int oma_doc_open_recovery(const char *snapshot, const char *originalPath) {
    if (!snapshot || oma_core_open_psd(snapshot)) return 1;
    Document *d = doc();
    if (!d) return 1;
    DocumentState next = d->state();
    // The selection the snapshot kept, as the selection again.
    for (auto it = next.channels.begin(); it != next.channels.end(); ++it)
        if ((*it)->name == kRecoverySelection) {
            next.selection = (*it)->pixels;
            next.channels.erase(it);
            break;
        }
    // Text edits caught midway: their starting points, for the resumed edit's Cancel.
    const std::string dir = directoryOf(snapshot);
    std::vector<int> ids;
    forEachLayer(next, [&](const Layer &l) {
        if (l.psd)
            for (const auto &b : l.psd->blocks)
                if (b.key == kEditCapsule || b.key == kRecoveryFill) { ids.push_back(l.id); break; }
    });
    for (int id : ids)
        editLayer(next, id, [&](Layer &l) {
            auto source = std::make_shared<PsdLayerSource>(*l.psd);
            for (auto b = source->blocks.begin(); b != source->blocks.end();) {
                if (b->key == kRecoveryFill) {
                    if (b->data.size() == sizeof(uint64_t)) {
                        uint64_t bits;
                        std::memcpy(&bits, b->data.data(), sizeof bits);
                        bits = GUINT64_FROM_BE(bits);
                        double value;
                        std::memcpy(&value, &bits, sizeof value);
                        if (value >= 0 && value <= 1) l.fill = value;
                    }
                    b = source->blocks.erase(b);
                    continue;
                }
                if (b->key != kEditCapsule) {
                    ++b;
                    continue;
                }
                std::shared_ptr<const Layer> before;
                if (openCapsule(b->data, id, dir, &before)) d->recoveredEdits[id] = before;
                b = source->blocks.erase(b);
            }
            l.psd = std::move(source);
        });
    d->replaceQuietly(std::move(next));
    // The snapshot is storage, never where the document saves: the original name for orientation.
    d->path = originalPath && *originalPath ? originalPath : "Recovered document.psd";
    d->recovered = true;
    d->untitled = false;
    notifyWhole();
    return 0;
}
#endif

}  // extern "C"
