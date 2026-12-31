//! Liquid-glass model shared by the GPU window renderer and the CPU export renderer.
//!
//! `scene()` computes per-frame geometry and parameters. The GPU shader
//! (`glass.wgsl`) evaluates the pixels from them. `render()` is a CPU reference
//! of the same math, used for PNG export.
//!
//! The panel is a rounded rectangle treated as a lens. Near its bevelled edge the
//! surface bends light strongly, so the background is sampled from displaced
//! positions (refraction), with a small blur and per-channel offsets (dispersion).
//! A specular rim is lit from the top-left, and the glass tint is blended on top.

use crate::config::Config;

/// Direction towards the light (top-left, normalised).
const LIGHT: (f32, f32) = (
    -std::f32::consts::FRAC_1_SQRT_2,
    -std::f32::consts::FRAC_1_SQRT_2,
);

#[derive(Clone, Copy, Debug)]
pub struct GlassParams {
    pub width: f32,
    pub height: f32,
    pub corner_radius: f32,
    /// Width of the refractive bevel band in pixels.
    pub bevel: f32,
    /// Displacement strength (multiplied by `bevel`).
    pub refraction: f32,
    /// Relative per-channel offset for chromatic dispersion.
    pub dispersion: f32,
    /// Blur tap distance in pixels.
    pub blur: f32,
    /// rgba, alpha is the tint strength.
    pub tint: [f32; 4],
    /// rgba, alpha scales the rim highlight.
    pub rim: [f32; 4],
    pub rim_strength: f32,
    pub speed: f32,
}

impl GlassParams {
    pub fn from_config(cfg: &Config) -> Self {
        Self {
            width: cfg.f32_or("glass.width", 460.0).max(8.0),
            height: cfg.f32_or("glass.height", 280.0).max(8.0),
            corner_radius: cfg.f32_or("glass.corner_radius", 42.0).max(0.0),
            bevel: cfg.f32_or("glass.bevel", 36.0).max(1.0),
            refraction: cfg.f32_or("glass.refraction", 0.9),
            dispersion: cfg.f32_or("glass.dispersion", 0.06),
            blur: cfg.f32_or("glass.blur", 6.0).max(0.0),
            tint: cfg.color_or("glass.tint", [1.0, 1.0, 1.0, 0.10]),
            rim: cfg.color_or("glass.rim_color", [1.0, 1.0, 1.0, 1.0]),
            rim_strength: cfg.f32_or("glass.rim_strength", 0.9),
            speed: cfg.f32_or("glass.speed", 0.8),
        }
    }
}

/// Per-frame inputs for the shader. Each field is a vec4 on the GPU side.
#[derive(Clone, Copy, Debug)]
pub struct Scene {
    /// width, height, time, unused
    pub screen: [f32; 4],
    /// centre x, centre y, half width, half height
    pub panel: [f32; 4],
    /// corner radius, bevel width, refraction displacement, dispersion
    pub shape: [f32; 4],
    /// blur radius, rim strength, unused, unused
    pub optics: [f32; 4],
    pub tint: [f32; 4],
    pub rim: [f32; 4],
}

/// Geometry and animation for one frame. `offset` is a user shift of the panel centre, in pixels.
pub fn scene(p: &GlassParams, w: usize, h: usize, t: f32, offset: (f32, f32)) -> Scene {
    let wf = w as f32;
    let hf = h as f32;
    let phase = t * p.speed;

    // Slight size breathing.
    let breathe = 1.0 + 0.04 * (phase * 1.3).sin();
    let hw = (p.width * 0.5 * breathe).min(wf * 0.5 - 4.0).max(4.0);
    let hh = (p.height * 0.5 * breathe).min(hf * 0.5 - 4.0).max(4.0);

    // Lissajous drift plus user offset, kept inside the window.
    let cx = (wf * 0.5 + (phase * 0.7).sin() * wf * 0.18 + offset.0).clamp(hw, (wf - hw).max(hw));
    let cy = (hf * 0.5 + (phase * 0.9).cos() * hf * 0.12 + offset.1).clamp(hh, (hf - hh).max(hh));

    // "Flow": refraction strength pulses over time.
    let flow = 1.0 + 0.25 * (phase * 2.0).sin();

    Scene {
        screen: [wf, hf, t, 0.0],
        panel: [cx, cy, hw, hh],
        shape: [
            p.corner_radius.min(hw.min(hh)),
            p.bevel,
            p.refraction * p.bevel * flow,
            p.dispersion,
        ],
        optics: [p.blur, p.rim_strength, 0.0, 0.0],
        tint: p.tint,
        rim: p.rim,
    }
}

/// Rounded-rectangle signed distance field (negative inside).
struct Panel {
    cx: f32,
    cy: f32,
    hw: f32,
    hh: f32,
    r: f32,
}

impl Panel {
    fn sdf(&self, x: f32, y: f32) -> f32 {
        let qx = (x - self.cx).abs() - (self.hw - self.r);
        let qy = (y - self.cy).abs() - (self.hh - self.r);
        let ox = qx.max(0.0);
        let oy = qy.max(0.0);
        (ox * ox + oy * oy).sqrt() + qx.max(qy).min(0.0) - self.r
    }

    /// Outward unit normal of the SDF, by central differences.
    fn gradient(&self, x: f32, y: f32) -> (f32, f32) {
        let e = 0.75;
        let gx = self.sdf(x + e, y) - self.sdf(x - e, y);
        let gy = self.sdf(x, y + e) - self.sdf(x, y - e);
        let len = (gx * gx + gy * gy).sqrt().max(1e-6);
        (gx / len, gy / len)
    }
}

fn smoothstep(e0: f32, e1: f32, x: f32) -> f32 {
    let t = ((x - e0) / (e1 - e0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// Procedural backdrop with colour, stripes, drifting orbs and a grid,
/// so refraction and blur are clearly visible.
fn background(x: f32, y: f32, w: f32, h: f32, t: f32) -> [f32; 3] {
    let u = x / w;
    let v = y / h;
    let mut c = [
        0.08 + 0.30 * u,
        0.07 + 0.22 * v,
        0.30 + 0.20 * (0.5 - 0.5 * (u * 3.0 + v * 2.0).sin()),
    ];

    let stripe = ((x * 0.045 + y * 0.03).sin() * 0.5 + 0.5) * 0.07;
    c[0] += stripe;
    c[1] += stripe * 0.6;
    c[2] += stripe;

    let orbs: [(f32, f32, f32, [f32; 3]); 3] = [
        (0.22, 0.32, 0.16, [1.0, 0.45, 0.15]),
        (0.78, 0.62, 0.14, [0.10, 0.85, 0.95]),
        (0.52, 0.86, 0.12, [0.95, 0.20, 0.70]),
    ];
    for (ox, oy, radius, col) in orbs {
        let drift = 0.03 * (t * 0.6 + oy * 5.0).sin();
        let dx = x - (ox + drift) * w;
        let dy = y - oy * h;
        let dist = (dx * dx + dy * dy).sqrt();
        let m = 1.0 - smoothstep(radius * h - 3.0, radius * h + 3.0, dist);
        for i in 0..3 {
            c[i] = c[i] * (1.0 - m) + col[i] * m;
        }
    }

    let cell = 48.0;
    let gx = x % cell;
    let gy = y % cell;
    let line_dist = gx.min(cell - gx).min(gy.min(cell - gy));
    let grid = (1.0 - smoothstep(0.0, 1.2, line_dist)) * 0.18;
    for ch in c.iter_mut() {
        *ch = (*ch + grid).clamp(0.0, 1.0);
    }
    c
}

/// Samples the backdrop through the bent surface, averaging a 3x3 blur kernel,
/// with per-channel displacement for dispersion.
fn refract(
    p: &GlassParams,
    px: f32,
    py: f32,
    g: (f32, f32),
    disp: f32,
    w: f32,
    h: f32,
    t: f32,
) -> [f32; 3] {
    let b = p.blur;
    let taps: [(f32, f32); 9] = [
        (0.0, 0.0),
        (b, 0.0),
        (-b, 0.0),
        (0.0, b),
        (0.0, -b),
        (b, b),
        (-b, b),
        (b, -b),
        (-b, -b),
    ];
    let mut out = [0.0f32; 3];
    for c in 0..3 {
        // Red bends less, blue bends more.
        let k = 1.0 + p.dispersion * (c as f32 - 1.0);
        let sx = px - g.0 * disp * k;
        let sy = py - g.1 * disp * k;
        let mut sum = 0.0;
        for &(ox, oy) in taps.iter() {
            sum += background(sx + ox, sy + oy, w, h, t)[c];
        }
        out[c] = sum / taps.len() as f32;
    }
    out
}

/// CPU reference renderer: packed RGB8 for one frame. Used for PNG export.
pub fn render(p: &GlassParams, w: usize, h: usize, t: f32, offset: (f32, f32)) -> Vec<u8> {
    let s = scene(p, w, h, t, offset);
    let wf = s.screen[0];
    let hf = s.screen[1];
    let panel = Panel {
        cx: s.panel[0],
        cy: s.panel[1],
        hw: s.panel[2],
        hh: s.panel[3],
        r: s.shape[0],
    };
    let refr = s.shape[2];

    let mut out = vec![0u8; w * h * 3];
    for y in 0..h {
        for x in 0..w {
            let px = x as f32 + 0.5;
            let py = y as f32 + 0.5;

            let mut col = background(px, py, wf, hf, t);

            // Soft drop shadow below the panel.
            let shadow_d = panel.sdf(px, py - 18.0);
            let shadow = 1.0 - smoothstep(-10.0, 40.0, shadow_d);
            for ch in col.iter_mut() {
                *ch *= 1.0 - 0.35 * shadow;
            }

            let d = panel.sdf(px, py);
            let alpha = (0.5 - d).clamp(0.0, 1.0);
            if alpha > 0.0 {
                let g = panel.gradient(px, py);
                // 0 at the edge, 1 at the inner end of the bevel.
                let s_depth = (-d / p.bevel).clamp(0.0, 1.0);
                let f = (1.0 - (1.0 - s_depth) * (1.0 - s_depth)).max(0.0).sqrt();
                let disp = refr * (1.0 - f);

                let mut glass = refract(p, px, py, g, disp, wf, hf, t);
                for c in 0..3 {
                    glass[c] = glass[c] * (1.0 - p.tint[3]) + p.tint[c] * p.tint[3];
                }

                let facing = (g.0 * LIGHT.0 + g.1 * LIGHT.1).max(0.0);
                let away = (-(g.0 * LIGHT.0 + g.1 * LIGHT.1)).max(0.0);
                // Broad bevel glow facing the light, thin specular line on the edge.
                let glow = (1.0 - f).powi(3) * facing * 0.6;
                let band = 1.0 - smoothstep(0.0, 2.0, -d);
                let spec = band * facing * facing * p.rim_strength;
                let shade = band * away * 0.35;

                for c in 0..3 {
                    let v = glass[c] + p.rim[c] * p.rim[3] * (glow + spec);
                    glass[c] = v * (1.0 - shade);
                }
                for c in 0..3 {
                    col[c] = col[c] * (1.0 - alpha) + glass[c] * alpha;
                }
            }

            let idx = (y * w + x) * 3;
            for c in 0..3 {
                out[idx + c] = (col[c].clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            }
        }
    }
    out
}
