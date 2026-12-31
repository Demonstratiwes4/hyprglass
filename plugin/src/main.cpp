// hyprglass: liquid-glass windows for Hyprland (v0.57.2 ABI).
//
// Before each window is drawn, a glass pass element is added behind it (windows stay sharp on top):
//   1. the backdrop under the window is captured (sharp, no blur);
//   2. that backdrop is drawn through a lens mesh: UVs are pulled toward the centre
//      near the bevelled edge, which bends the background like a glass rim;
//   3. the window is then drawn over it; window transparency (opacity < 1) lets the glass show through.
// Not done yet: per-pixel specular rim, chromatic dispersion, rounded corner clipping.

#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/helpers/DeformableMesh.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/desktop/types/OverridableVar.hpp>
#include <hyprland/src/render/gl/GLFramebuffer.hpp>
#include <hyprland/src/render/Framebuffer.hpp>
#include <GLES3/gl32.h>
#include <hyprland/src/output/Monitor.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
    constexpr float BEVEL_DEVICE_PX = 90.F; // width of the soft refractive edge, logical px at scale 1
    constexpr float GLASS_RADIUS    = 16.F;  // corner radius in logical px; keep equal to decoration:rounding
    constexpr float REFRACTION      = 0.35F; // displacement strength, multiplied by bevel width (soft, not strong)

    HANDLE                           g_handle = nullptr;
    std::vector<CHyprSignalListener> g_listeners;

    constexpr int    RINGS      = 6;    // refraction rings from the rim inwards
    constexpr int    SEG        = 8;    // segments per corner arc
    constexpr double PI         = 3.14159265358979323846;

    // Rounded-rect outline of `box` shrunk by `inset` (device px). Always 4*SEG points, in the same
    // order for every inset, so rings can be stitched index to index.
    std::vector<Vector2D> roundedRing(const CBox& box, double inset, double radius) {
        const double half = std::min<double>(box.w, box.h) * 0.5 - inset;
        const double r    = std::clamp(radius - inset, 0.0, std::max(half, 0.0));
        const double x0 = box.x + inset, y0 = box.y + inset;
        const double x1 = box.x + box.w - inset, y1 = box.y + box.h - inset;
        const double cx[4] = {x0 + r, x1 - r, x1 - r, x0 + r};
        const double cy[4] = {y0 + r, y0 + r, y1 - r, y1 - r};
        const double a0[4] = {PI, 1.5 * PI, 0.0, 0.5 * PI};

        std::vector<Vector2D> pts;
        pts.reserve(sc<size_t>(4 * SEG));
        for (int c = 0; c < 4; ++c) {
            for (int k = 0; k < SEG; ++k) {
                const double a = a0[c] + (PI / 2.0) * k / SEG;
                pts.emplace_back(cx[c] + r * std::cos(a), cy[c] + r * std::sin(a));
            }
        }
        return pts;
    }

    // Glass mesh over the rounded box. Rings step inwards from the rim; the outer rings are pulled
    // toward the centre (refraction), the inner area is filled with identity sampling.
    std::vector<SMeshRenderVertex> buildLensMesh(const CBox& box, const Vector2D& texSize, float scale, const Vector2D& tapOffset) {
        const double w           = box.w;
        const double h           = box.h;
        const double bevelPx     = std::min<double>(BEVEL_DEVICE_PX * scale, 0.45 * std::min(w, h));
        const double refractionPx = REFRACTION * bevelPx;
        const double radius      = std::min<double>(GLASS_RADIUS * scale, 0.5 * std::min(w, h));
        const double cx          = box.x + w * 0.5;
        const double cy          = box.y + h * 0.5;

        const auto toVertex = [&](const Vector2D& p, double disp) -> SMeshRenderVertex {
            double sx = p.x + tapOffset.x;
            double sy = p.y + tapOffset.y;
            if (disp > 0.0) {
                const double dx  = cx - p.x;
                const double dy  = cy - p.y;
                const double len = std::max(std::hypot(dx, dy), 1e-6);
                sx += dx / len * disp;
                sy += dy / len * disp;
            }
            return {
                .x = sc<float>((p.x - box.x) / w),
                .y = sc<float>((p.y - box.y) / h),
                .u = sc<float>(sx / texSize.x),
                .v = sc<float>(sy / texSize.y),
            };
        };

        const int n = 4 * SEG;
        std::vector<std::vector<Vector2D>>        rings;
        std::vector<std::vector<SMeshRenderVertex>> ringVerts;
        for (int k = 0; k <= RINGS; ++k) {
            const double inset = bevelPx * k / RINGS;
            const double s     = std::clamp(1.0 - inset / bevelPx, 0.0, 1.0);
            const double t     = s * s * (3.0 - 2.0 * s); // smoothstep
            const double disp  = refractionPx * t * t;

            rings.push_back(roundedRing(box, inset, radius));
            std::vector<SMeshRenderVertex> vs;
            vs.reserve(sc<size_t>(n));
            for (const auto& p : rings.back())
                vs.push_back(toVertex(p, disp));
            ringVerts.push_back(std::move(vs));
        }

        std::vector<SMeshRenderVertex> verts;
        verts.reserve(sc<size_t>(RINGS * n * 6 + n * 3));
        for (int k = 0; k < RINGS; ++k) {
            const auto& outer = ringVerts[k];
            const auto& inner = ringVerts[k + 1];
            for (int i = 0; i < n; ++i) {
                const int j = (i + 1) % n;
                verts.push_back(outer[i]);
                verts.push_back(inner[i]);
                verts.push_back(outer[j]);
                verts.push_back(outer[j]);
                verts.push_back(inner[i]);
                verts.push_back(inner[j]);
            }
        }

        // Interior: fan from the centre over the innermost ring, no displacement.
        const auto centre = toVertex(Vector2D{cx, cy}, 0.0);
        const auto& core  = rings[RINGS];
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            verts.push_back(centre);
            verts.push_back(toVertex(core[i], 0.0));
            verts.push_back(toVertex(core[j], 0.0));
        }
        return verts;
    }

    // DIAGNOSTIC: glass only in the ring around the window (outer box minus inner box), plain sampling.
    std::vector<SMeshRenderVertex> buildRingMesh(const CBox& outer, const CBox& inner, const Vector2D& texSize) {
        const auto v = [&](double px, double py) -> SMeshRenderVertex {
            return {
                .x = sc<float>((px - outer.x) / outer.w),
                .y = sc<float>((py - outer.y) / outer.h),
                .u = sc<float>(px / texSize.x),
                .v = sc<float>(py / texSize.y),
            };
        };
        const double ox0 = outer.x, oy0 = outer.y, ox1 = outer.x + outer.w, oy1 = outer.y + outer.h;
        const double ix0 = inner.x, iy0 = inner.y, ix1 = inner.x + inner.w, iy1 = inner.y + inner.h;
        const double quads[4][8] = {
            {ox0, oy0, ox1, oy0, ix1, iy0, ix0, iy0}, // top
            {ix0, iy1, ix1, iy1, ox1, oy1, ox0, oy1}, // bottom
            {ox0, oy0, ix0, iy0, ix0, iy1, ox0, oy1}, // left
            {ix1, iy0, ox1, oy0, ox1, oy1, ix1, iy1}, // right
        };
        std::vector<SMeshRenderVertex> verts;
        for (const auto& q : quads) {
            const auto a = v(q[0], q[1]), b = v(q[2], q[3]), c = v(q[4], q[5]), d = v(q[6], q[7]);
            verts.insert(verts.end(), {a, b, c, a, c, d});
        }
        return verts;
    }

    // Snapshot of the frame taken right before a glass pass; the glass samples this copy so it never
    // reads the framebuffer it is drawing into.
    SP<Render::IFramebuffer> g_snapshotFB;

    bool ensureSnapshot(const SP<Render::IFramebuffer>& src) {
        if (!g_snapshotFB)
            g_snapshotFB = g_pHyprRenderer->createFB("hyprglass-snapshot");
        if (!g_snapshotFB)
            return false;
        if (g_snapshotFB->m_size != src->m_size || g_snapshotFB->m_drmFormat != src->m_drmFormat) {
            if (!g_snapshotFB->alloc(sc<int>(src->m_size.x), sc<int>(src->m_size.y), src->m_drmFormat))
                return false;
        }
        return true;
    }

    class CGlassPassElement : public IPassElement {
      public:
        struct SData {
            CBox       box;
            float      scale = 1.F;
            PHLWINDOWREF owner;
            CBox       inner;       // DIAGNOSTIC: window box, excluded from the glass ring
            bool       ring = false; // DIAGNOSTIC: draw ring instead of lens
        };

        explicit CGlassPassElement(const SData& data) : m_data(data) {
            ;
        }

        virtual ~CGlassPassElement() = default;

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            CRegion damage = ctx.m_data.damage.copy();
            damage.intersect(m_data.box.x, m_data.box.y, m_data.box.w, m_data.box.h);
            if (damage.empty())
                return {};

            // Own pipeline: copy the frame as it is right now (it holds every window drawn so far,
            // i.e. the windows below this one), then draw it once through the lens mesh.
            const auto src = ctx.m_data.currentFB;
            if (!src || !ensureSnapshot(src))
                return {};
            const auto srcGL = dynamic_cast<Render::GL::CGLFramebuffer*>(src.get());
            const auto dstGL = dynamic_cast<Render::GL::CGLFramebuffer*>(g_snapshotFB.get());
            if (!srcGL || !dstGL)
                return {};

            Render::GL::g_pHyprOpenGL->setCapStatus(GL_SCISSOR_TEST, false);
            Render::GL::g_pHyprOpenGL->bindFramebuffer(GL_READ_FRAMEBUFFER, srcGL->getFBID());
            Render::GL::g_pHyprOpenGL->bindFramebuffer(GL_DRAW_FRAMEBUFFER, dstGL->getFBID());
            const int W = sc<int>(src->m_size.x);
            const int H = sc<int>(src->m_size.y);
            glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            src->bind();

            const auto tex = g_snapshotFB->getTexture();
            if (!tex || !tex->ok())
                return {};

            // Single pass, no blur: the glass shows the backdrop as it is (sharp), only refracted.
            if (m_data.ring) {
                // DIAGNOSTIC: solid red ring, proves the new build is loaded and drawing.
                const CBox& o = m_data.box;
                const CBox& i = m_data.inner;
                const CBox  rects[4] = {
                    CBox{o.x, o.y, o.w, i.y - o.y},
                    CBox{o.x, i.y + i.h, o.w, o.y + o.h - (i.y + i.h)},
                    CBox{o.x, i.y, i.x - o.x, i.h},
                    CBox{i.x + i.w, i.y, o.x + o.w - (i.x + i.w), i.h},
                };
                for (const auto& r : rects) {
                    CRectPassElement::SRectData rd;
                    rd.color = CHyprColor(1.0, 0.0, 0.0, 1.0);
                    rd.box   = r;
                    g_pHyprRenderer->draw(ctx, rd, damage);
                }
                return {};
            }
            const auto verts = m_data.ring ? buildRingMesh(m_data.box, m_data.inner, tex->m_size)
                                           : buildLensMesh(m_data.box, tex->m_size, m_data.scale, Vector2D{0.0, 0.0});
            Render::GL::g_pHyprOpenGL->renderTextureMesh(ctx, tex, m_data.box, verts,
                                                 Render::GL::CHyprOpenGLImpl::STextureRenderData{
                                                     .damage        = &damage,
                                                     .a             = 1.F,
                                                     .allowCustomUV = true,
                                                 });
            return {};
        }

        bool needsLiveBlur(Render::CRenderContext& ctx) override {
            return true;
        }

        bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
            return false;
        }

        const char* passName() override {
            return "CGlassPassElement";
        }

        ePassElementType type() override {
            return EK_CUSTOM;
        }

        std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
            return m_data.box.copy().scale(1.F / ctx.m_data.pMonitor->m_scale).round();
        }

      private:
        SData m_data;
    };

    void onRenderStage(Event::SRenderStageEvent ev) {
        if (ev.stage != RENDER_PRE_WINDOW || !ev.context || !ev.monitor)
            return;

        auto& ctx    = ev.context->get();
        auto  window = ctx.m_data.currentWindow.lock();
        if (!window)
            return;

        // Glass replaces Hyprland's own blur for this window. Without noblur, Hyprland composites the
        // window against its pre-frame blur cache, which does not contain the glass (hyprnux/hyprglass #46).
        if (window->m_ruleApplicator && !window->m_ruleApplicator->noBlur().valueOrDefault())
            window->m_ruleApplicator->noBlur().set(true, Desktop::Types::PRIORITY_SET_PROP);

        const auto scale = ev.monitor->m_scale;
        const auto pos   = window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const auto size  = window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

        CGlassPassElement::SData data;
        data.box   = CBox{Vector2D{(pos.x - ev.monitor->m_position.x) * scale, (pos.y - ev.monitor->m_position.y) * scale},
                          Vector2D{size.x * scale, size.y * scale}};
        data.scale = scale;
        data.owner = window;

        // DIAGNOSTIC: glass ring only, 40 logical px around the window, window interior untouched.
        constexpr double DIAG_RING_PX = 40.0;
        data.inner = data.box;
        data.ring  = true;
        data.box   = CBox{data.box.x - DIAG_RING_PX * scale, data.box.y - DIAG_RING_PX * scale,
                          data.box.w + 2.0 * DIAG_RING_PX * scale, data.box.h + 2.0 * DIAG_RING_PX * scale};

        // Use the renderer helper: it respects the current (nested) pass, so the glass is inserted
        // right before this window, not at the top level of the frame.
        g_pHyprRenderer->addPassElement(ctx, makeUnique<CGlassPassElement>(data));
    }
} // namespace

APICALL std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle = handle;
    g_listeners.push_back(Event::bus()->m_events.render.stage.listen(onRenderStage));

    return {"hyprglass", "Liquid glass windows (lens refraction over sharp backdrop)", "Demonstratiwes4", "0.2.0"};
}

APICALL void PLUGIN_EXIT() {
    g_listeners.clear();
}
