// hyprglass: liquid-glass windows for Hyprland (v0.57.2 ABI).
//
// After each window is drawn, a custom pass element is added over it:
//   1. the blurred backdrop under the window is captured (Hyprland's blur pipeline);
//   2. that backdrop is drawn through a lens mesh: UVs are pulled toward the centre
//      near the bevelled edge, which bends the background like a glass rim;
//   3. a light tint is drawn on top.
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
#include <hyprland/src/output/Monitor.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
    constexpr int   LENS_GRID       = 24;   // vertices per edge
    constexpr float BEVEL_DEVICE_PX = 36.F; // width of the refractive rim, logical px at scale 1
    constexpr float REFRACTION      = 0.9F; // displacement strength, multiplied by bevel width
    constexpr float RIM_ALPHA       = 0.85F; // opacity of the refractive rim only

    HANDLE                           g_handle = nullptr;
    std::vector<CHyprSignalListener> g_listeners;

    // Lens mesh over `box` (monitor-local device px). Vertex positions stay on the grid;
    // texture coordinates are pulled toward the centre near the edge, bending the backdrop.
    std::vector<SMeshRenderVertex> buildLensMesh(const CBox& box, const Vector2D& texSize, float scale) {
        const double bevelPx      = BEVEL_DEVICE_PX * scale;
        const double refractionPx = REFRACTION * bevelPx;
        const double cx           = box.x + box.w * 0.5;
        const double cy           = box.y + box.h * 0.5;

        const auto   edgeT = [&](int i, int j) -> double {
            const double px   = box.x + box.w * (sc<double>(i) / LENS_GRID);
            const double py   = box.y + box.h * (sc<double>(j) / LENS_GRID);
            const double edge = std::min({px - box.x, box.x + box.w - px, py - box.y, box.y + box.h - py});
            return std::clamp(1.0 - edge / bevelPx, 0.0, 1.0);
        };

        const auto   vertexAt = [&](int i, int j) -> SMeshRenderVertex {
            const double U    = sc<double>(i) / LENS_GRID;
            const double V    = sc<double>(j) / LENS_GRID;
            const double px   = box.x + box.w * U;
            const double py   = box.y + box.h * V;
            const double t    = edgeT(i, j);

            const double dx   = cx - px;
            const double dy   = cy - py;
            const double len  = std::max(std::hypot(dx, dy), 1e-6);
            const double s    = refractionPx * t * t / len;

            const double sx = px + dx * s;
            const double sy = py + dy * s;
            return {
                .x = sc<float>(U),
                .y = sc<float>(V),
                .u = sc<float>(sx / texSize.x),
                .v = sc<float>(sy / texSize.y),
            };
        };

        std::vector<SMeshRenderVertex> verts;
        verts.reserve(sc<size_t>(LENS_GRID) * LENS_GRID * 6);
        for (int j = 0; j < LENS_GRID; ++j) {
            for (int i = 0; i < LENS_GRID; ++i) {
                // Skip cells whose corners are all in the interior (t == 0): drawing there hides the window.
                if (edgeT(i, j) == 0.0 && edgeT(i + 1, j) == 0.0 && edgeT(i, j + 1) == 0.0 && edgeT(i + 1, j + 1) == 0.0)
                    continue;
                verts.emplace_back(vertexAt(i, j));
                verts.emplace_back(vertexAt(i, j + 1));
                verts.emplace_back(vertexAt(i + 1, j));
                verts.emplace_back(vertexAt(i + 1, j));
                verts.emplace_back(vertexAt(i, j + 1));
                verts.emplace_back(vertexAt(i + 1, j + 1));
            }
        }
        return verts;
    }

    class CGlassPassElement : public IPassElement {
      public:
        struct SData {
            CBox  box;
            float scale = 1.F;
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

            const auto blurred = g_pHyprRenderer->blurMainFramebuffer(ctx, 1.F, damage);
            const auto tex     = blurred ? blurred->getTexture() : nullptr;
            if (tex && tex->ok()) {
                const auto verts = buildLensMesh(m_data.box, tex->m_size, m_data.scale);
                Render::GL::g_pHyprOpenGL->renderTextureMesh(ctx, tex, m_data.box, verts,
                                                     Render::GL::CHyprOpenGLImpl::STextureRenderData{
                                                         .damage        = &damage,
                                                         .a             = RIM_ALPHA,
                                                         .allowCustomUV = true,
                                                     });
            }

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
        if (ev.stage != RENDER_POST_WINDOW || !ev.context || !ev.monitor)
            return;

        auto& ctx    = ev.context->get();
        auto  window = ctx.m_data.currentWindow.lock();
        if (!window)
            return;

        const auto scale = ev.monitor->m_scale;
        const auto pos   = window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const auto size  = window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

        CGlassPassElement::SData data;
        data.box   = CBox{Vector2D{(pos.x - ev.monitor->m_position.x) * scale, (pos.y - ev.monitor->m_position.y) * scale},
                          Vector2D{size.x * scale, size.y * scale}};
        data.scale = scale;

        ctx.m_pass.add(makeUnique<CGlassPassElement>(data));
    }
} // namespace

APICALL std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle = handle;
    g_listeners.push_back(Event::bus()->m_events.render.stage.listen(onRenderStage));

    return {"hyprglass", "Liquid glass windows (lens refraction over blurred backdrop)", "Demonstratiwes4", "0.2.0"};
}

APICALL void PLUGIN_EXIT() {
    g_listeners.clear();
}
