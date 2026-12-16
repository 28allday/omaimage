// Print-copy document operations. Colour conversions, plate editing and PDF
// serialization live outside the bridge and work on isolated document states.
#include "printplates.h"

#if BRIDGE_HERE
namespace oma::core::printing {
bool runJob(const Job &job, Report &result, std::string &error) {
    Document *d = doc();
    auto fail = [&](const std::string &why) {
        error = why;
        return false;
    };
    if (!d || d->id() != job.document) return fail("The selected document has changed. Open the print controls again.");
    const auto before = d->snapshot();
    if (job.action == Job::Inspect) {
        result.model = before->psd ? before->psd->mode : 3;
        result.depth = psdDepth(*before);
        result.tagged = !profileOf(*before).empty();
        for (const auto &c : before->channels)
            if (c->kind == SavedChannel::Spot) {
                double rgb[3] = {};
                channelColour(*c, rgb);
                result.inks.emplace_back(c->id, Ink{c->name, c->opacity, {rgb[0], rgb[1], rgb[2]}});
            }
        return true;
    }
    if (oma_progress_active() || strokeActive() || transformActive() || sessionLive() || oma_text_edit_current() >= 0 ||
        oma_ts_edit_pending() || before->quickMask)
        return fail("Finish the current edit and exit Quick Mask first.");
    const char *operation = job.action == Job::Copy          ? "Create Print Copy"
                            : job.action == Job::Paint       ? "Edit Colour Plate"
                            : job.action == Job::InkSettings ? "Edit Spot Ink"
                            : job.separations                ? "Separate Plates"
                                                             : "Create Print PDF";
    const auto token = oma_core_progress_begin(operation, 1);
    struct End {
        unsigned token;
        ~End() { oma_core_progress_end(token); }
    } end{token};
    auto tick = [&](double value) {
        oma_core_progress_step(value);
        return !oma_progress_cancelled() && doc() == d && d->snapshot() == before;
    };
    if (!tick(0)) return fail("Cancelled.");
    try {
        auto &e = engine();
        if (job.action == Job::Copy || job.action == Job::Output) {
            const auto profile = job.model == Lab && job.action == Job::Copy ? Profile{}
                                 : job.profile.empty()                       ? profileOf(*before)
                                                                             : job.profile;
            if (job.action == Job::Output) {
                Page page;
                if (!separate(*before, profile, page, error, [&](double v) { return tick(.5 * v); })) return false;
                return pdf(page, job.separations, result.output, error, [&](double v) { return tick(.5 + .5 * v); });
            }
            DocumentState next;
            if (!copyForPrint(*before, e.nextItemId++, job.model, profile, job.depth, next, error, tick)) return false;
            for (auto &c : next.channels) {
                auto copy = std::make_shared<SavedChannel>(*c);
                copy->id = e.nextItemId++;
                c = copy;
            }
            auto document = std::make_unique<Document>(e.nextDocumentId++, next.width, next.height, next.yResolution);
            document->limitHistory(e.historyStates);
            document->replaceQuietly(std::move(next));
            document->invalidateAll();
            document->markNeverSaved();
            document->path = std::string(job.model == Lab ? "Lab print " : "CMYK print ") + std::to_string(e.nextUntitled++);
            if (!tick(1)) return fail("Cancelled.");
            leaveDocument();
            e.documents.push_back(std::move(document));
            e.current = int(e.documents.size()) - 1;
            notifyWhole();
            if (e.handlers.resized) e.handlers.resized(e.handlers.resizedData);
            return true;
        }
        DocumentState next = *before;
        if (job.action == Job::Paint) {
            if (job.layer != oma_layer_selected_id() || next.selected.size() != 1 ||
                (inheritedLocks(next, job.layer) & kLockPixels))
                return fail("Select a single unlocked print layer.");
            if (!setPlate(next, job.layer, job.channel, job.value, error, tick)) return false;
        } else if (job.action == Job::InkSettings) {
            if (job.inkId >= 0 && !channelById(d, job.inkId)) return fail("The chosen spot ink no longer exists.");
            if (!spot(next, job.inkId >= 0 ? job.inkId : e.nextItemId++, job.ink, job.replace, error)) return false;
        } else
            return fail("Unknown print command.");
        if (!tick(1)) return fail("Cancelled.");
        d->commit(operation, std::move(next));
        d->invalidateAll();
        notifyWhole();
        return true;
    } catch (const std::bad_alloc &) {
        return fail("Not enough memory for the print operation.");
    }
}
} // namespace oma::core::printing
#endif
