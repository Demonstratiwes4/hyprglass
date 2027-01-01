// hyprglass: liquid-glass windows for Hyprland (v0.57.2 ABI).
//
// Before each window is drawn, a glass pass element is added behind it (windows stay sharp on top):
//   1. the backdrop under the window is captured;
//   2. that backdrop is drawn through a lens mesh: UVs are pulled toward the centre
//      near the bevelled edge, which bends the background like a glass rim;
//   3. the window is then drawn over it; window transparency (opacity < 1) lets the glass show through.
// Not done yet: per-pixel specular rim, chromatic dispersion, rounded corner clipping.

#include <cstdlib>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/protocols/types/SurfaceState.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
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
#include <cstdio>
#include <set>
#include <string>
#include <cstddef>
#include <cmath>
#include <vector>

namespace {
    constexpr float BEVEL_DEVICE_PX = 90.F; // width of the soft refractive edge, logical px at scale 1
    constexpr float BLUR_DEVICE_PX  = 2.F;   // slight backdrop blur, logical px at scale 1
    constexpr int   BLUR_TAPS       = 9;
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

    // Diagnostics: the Hyprland rolling log is flooded by DEBUG lines, so status goes to a file.
    // Each distinct message is written once.
    void diag(const std::string& msg) {
        static std::set<std::string> seen;
        if (!seen.insert(msg).second)
            return;
        if (FILE* f = std::fopen("/tmp/hyprglass.log", "a")) {
            std::fprintf(f, "%s\n", msg.c_str());
            std::fclose(f);
        }
    }

    // Glass shader: refracted backdrop (snapshot, lightly blurred) shown only where the window itself
    // is transparent. Where the window has content (alpha 1) the glass is removed, so text stays clean.
    constexpr const char* GLASS_VERT = R"(#version 300 es
uniform mat3 uProj;
layout(location = 0) in vec2 aPos;  // position inside the glass box, 0..1
layout(location = 1) in vec2 aSnap; // refracted uv into the backdrop snapshot
out vec2 vSnap;
out vec2 vWin;
void main() {
    gl_Position = vec4((uProj * vec3(aPos, 1.0)).xy, 0.0, 1.0);
    vSnap = aSnap;
    vWin  = vec2(aPos.x, 1.0 - aPos.y); // window texture is sampled top-down
}
)";

    constexpr const char* GLASS_FRAG = R"(#version 300 es
precision highp float;
uniform sampler2D uSnap;
uniform sampler2D uWin;
uniform vec2  uTexel;
uniform float uAlpha;
in vec2 vSnap;
in vec2 vWin;
out vec4 fragColor;
void main() {
    vec3 c = texture(uSnap, vSnap).rgb;
    c += texture(uSnap, vSnap + vec2( uTexel.x, 0.0)).rgb;
    c += texture(uSnap, vSnap + vec2(-uTexel.x, 0.0)).rgb;
    c += texture(uSnap, vSnap + vec2(0.0,  uTexel.y)).rgb;
    c += texture(uSnap, vSnap + vec2(0.0, -uTexel.y)).rgb;
    c /= 5.0;
    // Full alpha under the window: the window is composited on top, so its own opacity decides
    // how much glass shows through and its text stays sharp.
    fragColor = vec4(c, uAlpha);
}
)";

    struct SGlassGL {
        GLuint prog = 0, vao = 0, vbo = 0;
        GLint  locProj = -1, locSnap = -1, locWin = -1, locTexel = -1, locAlpha = -1;
        bool   failed = false;
    };
    SGlassGL g_gl;

    GLuint compileShader(GLenum type, const char* src) {
        const GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            GLchar info[1024] = {};
            glGetShaderInfoLog(sh, sizeof(info), nullptr, info);
            diag(std::string("shader compile failed: ") + info);
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    }

    bool ensureGlassProgram() {
        if (g_gl.prog)
            return true;
        if (g_gl.failed)
            return false;

        const GLuint vs = compileShader(GL_VERTEX_SHADER, GLASS_VERT);
        const GLuint fs = compileShader(GL_FRAGMENT_SHADER, GLASS_FRAG);
        if (!vs || !fs) {
            g_gl.failed = true;
            return false;
        }

        const GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "aPos");
        glBindAttribLocation(prog, 1, "aSnap");
        glLinkProgram(prog);
        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            GLchar info[1024] = {};
            glGetProgramInfoLog(prog, sizeof(info), nullptr, info);
            diag(std::string("shader link failed: ") + info);
            glDeleteProgram(prog);
            g_gl.failed = true;
            return false;
        }
        diag("glass shader linked");

        g_gl.prog     = prog;
        g_gl.locProj  = glGetUniformLocation(prog, "uProj");
        g_gl.locSnap  = glGetUniformLocation(prog, "uSnap");
        g_gl.locWin   = glGetUniformLocation(prog, "uWin");
        g_gl.locTexel = glGetUniformLocation(prog, "uTexel");
        g_gl.locAlpha = glGetUniformLocation(prog, "uAlpha");
        glGenVertexArrays(1, &g_gl.vao);
        glGenBuffers(1, &g_gl.vbo);
        return true;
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

    // Backdrop captured once per frame at RENDER_PRE_WINDOWS, before any window is drawn, so the
    // glass only ever sees the wallpaper and layers underneath, never the windows themselves.
    bool g_backdropReady = false;

    bool captureBackdrop(const SP<Render::IFramebuffer>& src) {
        if (!src || !ensureSnapshot(src))
            return false;
        const auto srcGL = dynamic_cast<Render::GL::CGLFramebuffer*>(src.get());
        const auto dstGL = dynamic_cast<Render::GL::CGLFramebuffer*>(g_snapshotFB.get());
        if (!srcGL || !dstGL)
            return false;
        Render::GL::g_pHyprOpenGL->setCapStatus(GL_SCISSOR_TEST, false);
        Render::GL::g_pHyprOpenGL->bindFramebuffer(GL_READ_FRAMEBUFFER, srcGL->getFBID());
        Render::GL::g_pHyprOpenGL->bindFramebuffer(GL_DRAW_FRAMEBUFFER, dstGL->getFBID());
        const int W = sc<int>(src->m_size.x);
        const int H = sc<int>(src->m_size.y);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        src->bind();
        return true;
    }

    // Pass element that performs the capture in draw order, i.e. before the window elements.
    class CBackdropCopyElement : public IPassElement {
      public:
        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            g_backdropReady = captureBackdrop(ctx.m_data.currentFB);
            return {};
        }

        bool needsLiveBlur(Render::CRenderContext& ctx) override {
            return false;
        }

        bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
            return false;
        }

        const char* passName() override {
            return "CBackdropCopyElement";
        }

        ePassElementType type() override {
            return EK_CUSTOM;
        }

        bool undiscardable(Render::CRenderContext& ctx) override {
            return true;
        }

        std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
            return std::nullopt;
        }
    };

    class CGlassPassElement : public IPassElement {
      public:
        struct SData {
            CBox       box;
            float      scale = 1.F;
            PHLWINDOWREF owner;
            SP<Render::ITexture> windowTex; // the window's own surface, used as alpha mask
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

            // The backdrop was captured at RENDER_PRE_WINDOWS; draw the glass from that copy.
            const auto src = ctx.m_data.currentFB;
            if (!src || !g_snapshotFB || !g_backdropReady)
                return {};
            const auto dstGL = dynamic_cast<Render::GL::CGLFramebuffer*>(g_snapshotFB.get());
            if (!dstGL)
                return {};
            const int W = sc<int>(src->m_size.x);
            const int H = sc<int>(src->m_size.y);
            Render::GL::g_pHyprOpenGL->setCapStatus(GL_SCISSOR_TEST, false);
            src->bind();

            // Diagnostics: how often the pass draws, and what the snapshot holds near the left rim.
            static int draws = 0;
            ++draws;
            if (draws <= 300 || draws % 100 == 0) {
                Render::GL::g_pHyprOpenGL->bindFramebuffer(GL_READ_FRAMEBUFFER, dstGL->getFBID());
                const int sx = sc<int>(m_data.box.x + 12.0);
                const int sy = sc<int>(H - (m_data.box.y + m_data.box.h * 0.5));
                unsigned char px[4] = {0, 0, 0, 0};
                glReadPixels(sx, sy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                // Far corner (10,10 from the top-left) sits outside the window: it must show the wallpaper.
                unsigned char corner[4] = {0, 0, 0, 0};
                glReadPixels(10, H - 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
                src->bind();
                diag("glass draws=" + std::to_string(draws) + " snapshot sample=" + std::to_string(px[0]) + "," + std::to_string(px[1]) + "," + std::to_string(px[2]) +
                     "," + std::to_string(px[3]) + " corner=" + std::to_string(corner[0]) + "," + std::to_string(corner[1]) + "," + std::to_string(corner[2]) + " box=" + std::to_string(sc<int>(m_data.box.x)) + "," + std::to_string(sc<int>(m_data.box.y)) + " " +
                     std::to_string(sc<int>(m_data.box.w)) + "x" + std::to_string(sc<int>(m_data.box.h)) + " fb=" + std::to_string(W) + "x" + std::to_string(H));
            }

            // Probe only (HG_PROBE_MAGENTA): paint the glass box magenta right where the pass runs.
            // If the window covers it in the final frame, the window is drawn after the glass.
            if (std::getenv("HG_PROBE_MAGENTA")) {
                src->bind();
                glEnable(GL_SCISSOR_TEST);
                glScissor(sc<int>(m_data.box.x), sc<int>(H - m_data.box.y - m_data.box.h), sc<int>(m_data.box.w), sc<int>(m_data.box.h));
                glClearColor(1.0F, 0.0F, 1.0F, 1.0F);
                glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                return {};
            }

            const auto tex = g_snapshotFB->getTexture();
            if (!tex || !tex->ok())
                return {};

            diag("draw entered");
            if (!ensureGlassProgram()) {
                diag("ensureGlassProgram failed");
                return {};
            }
            if (!m_data.windowTex || !m_data.windowTex->ok()) {
                static bool warned = false;
                if (!warned) {
                    warned = true;
                    diag("window texture missing, glass skipped");
                }
                return {};
            }
            {
                static bool loggedDraw = false;
                if (!loggedDraw) {
                    loggedDraw = true;
                    diag("glass pass drawing windowTex format=0x" + std::to_string(m_data.windowTex->m_drmFormat) + " size=" + std::to_string(sc<int>(m_data.windowTex->m_size.x)) + "x" + std::to_string(sc<int>(m_data.windowTex->m_size.y)) + " (XR24=0x34325258 AR24=0x34325241)");
                }
            }

            const auto verts = buildLensMesh(m_data.box, tex->m_size, m_data.scale, Vector2D{0.0, 0.0});
            const double r   = BLUR_DEVICE_PX * m_data.scale;
            const auto   mat = g_pHyprRenderer->projectBoxToTarget(ctx, m_data.box);

            glUseProgram(g_gl.prog);
            glBindVertexArray(g_gl.vao);
            glBindBuffer(GL_ARRAY_BUFFER, g_gl.vbo);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(SMeshRenderVertex)), verts.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(SMeshRenderVertex), reinterpret_cast<const void*>(offsetof(SMeshRenderVertex, x)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(SMeshRenderVertex), reinterpret_cast<const void*>(offsetof(SMeshRenderVertex, u)));

            glUniformMatrix3fv(g_gl.locProj, 1, GL_TRUE, mat.getMatrix().data());
            glUniform1i(g_gl.locSnap, 0);
            glUniform1i(g_gl.locWin, 1);
            glUniform2f(g_gl.locTexel, static_cast<float>(r / tex->m_size.x), static_cast<float>(r / tex->m_size.y));
            glUniform1f(g_gl.locAlpha, 1.F);

            glActiveTexture(GL_TEXTURE0);
            tex->bind();
            glActiveTexture(GL_TEXTURE1);
            m_data.windowTex->bind();
            glActiveTexture(GL_TEXTURE0);

            Render::GL::g_pHyprOpenGL->blend(true);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            Render::GL::g_pHyprOpenGL->setCapStatus(GL_SCISSOR_TEST, true);
            damage.forEachRect([&ctx, &verts](const auto& RECT) {
                Render::GL::g_pHyprOpenGL->scissor(ctx, &RECT, ctx.m_data.transformDamage);
                glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));
            });
            Render::GL::g_pHyprOpenGL->setCapStatus(GL_SCISSOR_TEST, false);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // Hyprland composites premultiplied

            m_data.windowTex->unbind();
            glActiveTexture(GL_TEXTURE1);
            glActiveTexture(GL_TEXTURE0);
            tex->unbind();
            glDisableVertexAttribArray(0);
            glDisableVertexAttribArray(1);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            glBindVertexArray(0);
            glUseProgram(0);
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

    // Probe only (HG_PROBE_ORDER): reads the window's pixel when the pass reaches this element.
    // Markers at several stages show when the window content is already in the frame.
    class COrderProbeElement : public IPassElement {
      public:
        explicit COrderProbeElement(std::string tag) : m_tag(std::move(tag)) {}

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            static int seq = 0;
            const auto fb = ctx.m_data.currentFB;
            if (!fb)
                return {};
            const int H = sc<int>(fb->m_size.y);
            fb->bind();
            unsigned char inside[4] = {0, 0, 0, 0};
            unsigned char corner[4] = {0, 0, 0, 0};
            glReadPixels(213, H - 384, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, inside);
            glReadPixels(10, H - 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
            diag("order seq=" + std::to_string(++seq) + " at=" + m_tag + " inside=" + std::to_string(inside[0]) + "," + std::to_string(inside[1]) + "," + std::to_string(inside[2]) +
                 " corner=" + std::to_string(corner[0]) + "," + std::to_string(corner[1]) + "," + std::to_string(corner[2]));
            return {};
        }

        bool needsLiveBlur(Render::CRenderContext& ctx) override {
            return false;
        }

        bool needsPrecomputeBlur(Render::CRenderContext& ctx) override {
            return false;
        }

        const char* passName() override {
            return "COrderProbeElement";
        }

        ePassElementType type() override {
            return EK_CUSTOM;
        }

        bool undiscardable(Render::CRenderContext& ctx) override {
            return true;
        }

        std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
            return std::nullopt;
        }

      private:
        std::string m_tag;
    };

    void onRenderStage(Event::SRenderStageEvent ev) {
        if (ev.stage == RENDER_PRE_WINDOW)
            diag("stage PRE_WINDOW seen");
        if (ev.stage == RENDER_PRE_WINDOWS && ev.context && ev.monitor)
            g_pHyprRenderer->addPassElement(ev.context->get(), makeUnique<CBackdropCopyElement>());
        if (std::getenv("HG_PROBE_ORDER") && ev.context && ev.monitor) {
            const char* tag = nullptr;
            if (ev.stage == RENDER_PRE_WINDOWS)
                tag = "PRE_WINDOWS";
            else if (ev.stage == RENDER_PRE_WINDOW)
                tag = "PRE_WINDOW";
            else if (ev.stage == RENDER_POST_WINDOW)
                tag = "POST_WINDOW";
            else if (ev.stage == RENDER_POST_WINDOWS)
                tag = "POST_WINDOWS";
            if (tag)
                g_pHyprRenderer->addPassElement(ev.context->get(), makeUnique<COrderProbeElement>(tag));
        }
        // Probe only (HG_PROBE_POST): insert the magenta probe after the window instead of before it.
        const bool postProbe = std::getenv("HG_PROBE_POST") != nullptr;
        if (postProbe ? ev.stage != RENDER_POST_WINDOW : ev.stage != RENDER_PRE_WINDOW)
            return;
        if (!ev.context || !ev.monitor)
            return;

        auto& ctx    = ev.context->get();
        auto  window = ctx.m_data.currentWindow.lock();
        if (!window) {
            diag("PRE_WINDOW without currentWindow");
            return;
        }
        diag("PRE_WINDOW with window");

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
        if (!window->wlSurface() || !window->wlSurface()->resource()) {
            diag("window has no surface resource");
            return;
        }
        data.windowTex = window->wlSurface()->resource()->m_current.texture;
        if (data.windowTex) {
            diag("glass window surface tex size=" + std::to_string(sc<int>(data.windowTex->m_size.x)) + "x" + std::to_string(sc<int>(data.windowTex->m_size.y)) +
                 " bufferSize=" + std::to_string(sc<int>(window->wlSurface()->resource()->m_current.bufferSize.x)) + "x" +
                 std::to_string(sc<int>(window->wlSurface()->resource()->m_current.bufferSize.y)) + " opaque=" + std::to_string(data.windowTex->m_opaque) +
                 " window size=" + std::to_string(sc<int>(size.x)) + "x" + std::to_string(sc<int>(size.y)));
        } else
            diag("glass window surface has no texture");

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
