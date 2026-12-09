// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 See PresentRotator.h.

#include "PresentRotator.h"
#include "PresentRotation.h"

#include <ge/sprite.h>

#include "sokol_gfx.h"

#include <spdlog/spdlog.h>

namespace ge {

struct PresentRotator::M {
    int w = 0, h = 0;
    int samples = 1;
    sg_image color{};    // the render target (multisampled when samples > 1)
    sg_image depth{};
    sg_view colorAtt{};
    sg_view depthAtt{};
    sg_view resolveAtt{};
    // The single-sampled image the blit samples (the resolve target when
    // multisampled, else `color` itself), wrapped as a Sprite for its
    // texture view and draw path. Owns that image and view.
    Sprite frame;

    void destroy() {
        frame.destroy();  // the sampled image + its texture view
        if (sg_isvalid()) {
            if (resolveAtt.id) sg_destroy_view(resolveAtt);
            if (depthAtt.id) sg_destroy_view(depthAtt);
            if (colorAtt.id) sg_destroy_view(colorAtt);
            if (depth.id) sg_destroy_image(depth);
            // `color` is the sampled image (already freed by frame) unless
            // multisampled.
            if (samples > 1 && color.id) sg_destroy_image(color);
        }
        color = depth = {};
        colorAtt = depthAtt = resolveAtt = {};
        w = h = 0;
    }

    void ensure(int fw, int fh) {
        if (fw == w && fh == h && frame.view.id) return;
        destroy();
        const sg_desc d = sg_query_desc();
        const sg_pixel_format colorFmt = d.environment.defaults.color_format;
        const sg_pixel_format depthFmt = d.environment.defaults.depth_format;
        samples = d.environment.defaults.sample_count > 1 ? d.environment.defaults.sample_count : 1;

        sg_image_desc cd{};
        cd.usage.color_attachment = true;
        cd.width = fw;
        cd.height = fh;
        cd.pixel_format = colorFmt;
        cd.sample_count = samples;
        cd.label = "ge.present.color";
        color = sg_make_image(&cd);

        sg_image sampled = color;
        if (samples > 1) {
            sg_image_desc rd = cd;
            rd.usage.color_attachment = false;
            rd.usage.resolve_attachment = true;
            rd.sample_count = 1;
            rd.label = "ge.present.resolve";
            sampled = sg_make_image(&rd);
            sg_view_desc rv{};
            rv.resolve_attachment.image = sampled;
            resolveAtt = sg_make_view(&rv);
        }
        if (depthFmt != SG_PIXELFORMAT_NONE) {
            sg_image_desc dd{};
            dd.usage.depth_stencil_attachment = true;
            dd.width = fw;
            dd.height = fh;
            dd.pixel_format = depthFmt;
            dd.sample_count = samples;
            dd.label = "ge.present.depth";
            depth = sg_make_image(&dd);
            sg_view_desc dv{};
            dv.depth_stencil_attachment.image = depth;
            depthAtt = sg_make_view(&dv);
        }
        sg_view_desc cv{};
        cv.color_attachment.image = color;
        colorAtt = sg_make_view(&cv);

        sg_view_desc tv{};
        tv.texture.image = sampled;
        frame.tex = sampled;
        frame.view = sg_make_view(&tv);
        frame.width = fw;
        frame.height = fh;
        w = fw;
        h = fh;
        SPDLOG_INFO("PresentRotator: offscreen frame {}x{} ({} sample{})", fw, fh,
                    samples, samples > 1 ? "s" : "");
    }
};

PresentRotator::PresentRotator() : m(std::make_unique<M>()) {}
PresentRotator::~PresentRotator() { m->destroy(); }

void PresentRotator::begin(int w, int h, const float clear[4]) {
    m->ensure(w, h);
    sg_pass pass{};
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.action.colors[0].clear_value = {clear[0], clear[1], clear[2], clear[3]};
    if (m->samples > 1) {
        pass.action.colors[0].store_action = SG_STOREACTION_DONTCARE;
        pass.attachments.resolves[0] = m->resolveAtt;
    }
    pass.action.depth.load_action = SG_LOADACTION_CLEAR;
    pass.action.depth.clear_value = 1.0f;
    pass.action.stencil.load_action = SG_LOADACTION_CLEAR;
    pass.attachments.colors[0] = m->colorAtt;
    pass.attachments.depth_stencil = m->depthAtt;
    pass.label = "ge.present.frame";
    sg_begin_pass(&pass);
}

void PresentRotator::end() { sg_end_pass(); }

void PresentRotator::blit(PresentRotation r) {
    if (!m->frame.view.id) return;
    m->frame.draw(detail::blitMatrix(r, sg_query_features().origin_top_left));
}

void PresentRotator::release() { m->destroy(); }

}  // namespace ge
