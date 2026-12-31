// hyprglass: liquid-glass backdrop for Hyprland windows.
//
// Stage 1 (this file): after each window is drawn, a frosted backdrop rect with a tint
// is added to the render pass over that window. It uses Hyprland's own blur pipeline.
// Stage 2 (next): a custom pass element with a refraction shader replaces the rect.

#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/output/Monitor.hpp>

#include <vector>

namespace {
    HANDLE                           g_handle = nullptr;
    std::vector<CHyprSignalListener> g_listeners;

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

        // Monitor-local, device pixels (CRectPassElement scales back by the monitor scale).
        CRectPassElement::SRectData data;
        data.box           = CBox{Vector2D{(pos.x - ev.monitor->m_position.x) * scale, (pos.y - ev.monitor->m_position.y) * scale}, Vector2D{size.x * scale, size.y * scale}};
        data.color         = CHyprColor(1.0, 1.0, 1.0, 0.12);
        data.round         = static_cast<int>(window->presentation().rounding() * scale);
        data.roundingPower = window->presentation().roundingPower();
        data.blur          = true;
        data.blurA         = 1.0F;

        ctx.m_pass.add(makeUnique<CRectPassElement>(data));
    }
} // namespace

APICALL std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle = handle;
    g_listeners.push_back(Event::bus()->m_events.render.stage.listen(onRenderStage));

    return {"hyprglass", "Liquid glass backdrop over windows", "Demonstratiwes4", "0.1.0"};
}

APICALL void PLUGIN_EXIT() {
    g_listeners.clear();
}
