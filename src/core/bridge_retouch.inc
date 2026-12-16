// Selection-based retouching. Draw into new layers above the visible
// composite. No part of an interrupted repair reaches the document.
#include "retouch.h"
#include "worker/synthesis.h"

namespace bridge {
inline void retouchSelection(int tool, int dx, int dy, double adaptation) {
    Document *d = doc();
    if (!d || (!dx && !dy) || !d->state().selection || d->state().quickMask) return;
    const auto &st = d->state();
    const Rect box = selectionBounds(st.selection);
    const Rect other{box.x + dx, box.y + dy, box.w, box.h};
    if (box.empty() || !(other.intersected({0,0,st.width,st.height}) == other)) {
        refuse("Keep the whole selection inside the canvas.");
        return;
    }
    if (box.w > 2048 || box.h > 2048 || std::size_t(box.w) * box.h > kFillMaxPixels) {
        refuse("Choose a smaller area for this repair.");
        return;
    }
    const bool patch = tool == OMA_TOOL_PATCH, move = tool == OMA_TOOL_AWARE_MOVE;
    const char *name = patch ? "Patch" : move ? "Content-Aware Move" : "Content-Aware Extend";
    const Rect source = patch ? other : box, target = patch ? box : other;
    const auto mask = readSelection(st.selection, box);
    const int w = box.w + 2, h = box.h + 2;
    const std::size_t n = std::size_t(w) * h;
    std::vector<float> sample(n*4), dest(n*4), coverage(n), healed(n*4);
    const auto &image = d->composite();
    image.read({source.x-1,source.y-1,w,h},sample.data());
    image.read({target.x-1,target.y-1,w,h},dest.data());
    st.encoding->toLinear(sample.data(),n);
    st.encoding->toLinear(dest.data(),n);
    bool visible = false;
    for (int y=0; y<box.h; ++y) for (int x=0; x<box.w; ++x) {
        const int at = (y+1)*w+x+1;
        coverage[at] = mask.values[y*box.w+x] * std::clamp(sample[4*at+3],0.f,1.f);
        visible |= coverage[at] > 0;
    }
    if (!visible) { refuse("Choose visible source pixels to sample."); return; }
    const int id = d->id();
    const auto revision = d->revision();
    DocumentState next = st;
    struct Progress {
        unsigned token;
        ~Progress() { oma_core_progress_end(token); }
    } progress{oma_core_progress_begin(name,1)};
    if (oma_progress_cancelled() || doc()!=d || d->id()!=id || d->revision()!=revision) return;
    if (move) {
        std::unique_ptr<OmaFill> repair(fillFrom(mask.values,box.x,box.y,box.w,box.h,48));
        if (!repair) return;
        const int result = oma::synthesis::fill(repair->width,repair->height,repair->input,repair->result,[](double fraction) {
            oma_core_progress_step(fraction*.8);
            return oma_progress_cancelled()!=0;
        });
        if (result) {
            if (result!=7) refuse("Include more surrounding texture for the repair.");
            return;
        }
        auto background = std::make_shared<Layer>();
        background->id = engine().nextItemId++;
        background->name = "Move — repaired background";
        background->x = box.x;
        background->y = box.y;
        background->pixels = Surface(box.w,box.h);
        for (std::size_t i=0; i<repair->coverage.size(); ++i) repair->result[4*i+3] = repair->coverage[i];
        next.encoding->fromLinear(repair->result.data(),repair->coverage.size());
        background->pixels.write({0,0,box.w,box.h},
            repair->result.data()+4*((box.y-repair->y)*repair->width+box.x-repair->x),4*repair->width);
        insertLayer(next,background,-1,0);
    }
    oma_core_progress_step(.82);
    if (oma_progress_cancelled()) return;
    if (adaptation>0) healPatch(sample.data(),dest.data(),coverage.data(),w,h,healed.data(),false);
    for (std::size_t i=0; i<n; ++i) {
        for (int c=0;c<3;++c) {
            auto &value = sample[4*i+c];
            value = coverage[i]>0 ? float(value + adaptation*(healed[4*i+c]-value)) : 0;
        }
        sample[4*i+3] = coverage[i];
    }
    next.encoding->fromLinear(sample.data(),n);
    auto layer = std::make_shared<Layer>();
    layer->id = engine().nextItemId++;
    layer->name = name;
    layer->x = target.x;
    layer->y = target.y;
    layer->pixels = Surface(target.w,target.h);
    layer->pixels.write({0,0,target.w,target.h}, sample.data()+4*(w+1),4*w);
    insertLayer(next,layer,-1,0);
    next.selected = {layer->id};
    if (!patch) next.selection = movedSelection(next.selection,next.width,next.height,dx,dy);
    oma_core_progress_step(1);
    if (oma_progress_cancelled() || doc()!=d || d->id()!=id || d->revision()!=revision) return;
    d->commit(name,std::move(next));
    notify();
}
}  // namespace bridge
