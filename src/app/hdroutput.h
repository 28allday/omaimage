#pragma once

#include <libplacebo/renderer.h>
#include <libplacebo/swapchain.h>
#include <libplacebo/utils/upload.h>
#include <algorithm>
#include <cmath>

namespace hdr {

class Renderer {
public:
    explicit Renderer(pl_gpu gpu) : device(gpu), renderer(pl_renderer_create(nullptr, gpu)) {}
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    ~Renderer() {
        pl_tex_destroy(device, &texture);
        pl_renderer_destroy(&renderer);
    }

    static bool supported(const pl_swapchain_frame &frame) {
        if (!frame.fbo || !frame.fbo->params.format) return false;
        const auto *format = frame.fbo->params.format;
        if (format->num_components < 3 || format->component_depth[0] < 10) return false;
        const auto trc = frame.color_space.transfer;
        return trc == PL_COLOR_TRC_PQ || trc == PL_COLOR_TRC_HLG ||
               (trc == PL_COLOR_TRC_LINEAR && format->type == PL_FMT_FLOAT && pl_color_space_is_hdr(&frame.color_space));
    }

    bool draw(const float *pixels, int w, int h, const pl_swapchain_frame &frame) {
        if (!renderer || !pixels || w < 1 || h < 1 || !supported(frame)) return false;
        pl_frame src{}, dst{};
        pl_frame_from_swapchain(&dst, &frame);
        pl_plane_data data{};
        data.type = PL_FMT_FLOAT;
        data.width = w;
        data.height = h;
        data.pixel_stride = 4 * sizeof(float);
        data.pixels = pixels;
        for (int k = 0; k < 4; ++k) {
            data.component_size[k] = 32;
            data.component_map[k] = k;
        }
        if (!pl_upload_plane(device, &src.planes[0], &texture, &data)) return false;
        src.num_planes = 1;
        src.repr = pl_color_repr_rgb;
        src.repr.alpha = PL_ALPHA_INDEPENDENT;
        src.color = pl_color_space_srgb;
        src.color.transfer = PL_COLOR_TRC_LINEAR;
        // Leave headroom through the HDR10 mastering range for super-white pixels.
        src.color.hdr.max_luma = 1000;
        src.color.hdr.min_luma = .001f;
        const float width = float(frame.fbo->params.w), height = float(frame.fbo->params.h);
        const float scale = std::min(width / w, height / h);
        const float left = std::round((width - w * scale) / 2);
        const float top = std::round((height - h * scale) / 2);
        dst.crop = {left, top, width - left, height - top};
        if (frame.flipped) std::swap(dst.crop.y0, dst.crop.y1);
        return pl_render_image(renderer, &src, &dst, &pl_render_default_params);
    }
private:
    pl_gpu device;
    pl_renderer renderer;
    pl_tex texture = nullptr;
};
}
