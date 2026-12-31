// Liquid-glass panel, evaluated per pixel on the GPU.
// Mirrors the CPU reference in glass.rs (background, SDF, refraction, rim, shadow).

struct Uniforms {
    screen: vec4<f32>,  // width, height, time, unused
    panel: vec4<f32>,   // centre x, centre y, half width, half height
    shape: vec4<f32>,   // corner radius, bevel width, refraction displacement, dispersion
    optics: vec4<f32>,  // blur radius, rim strength, unused, unused
    tint: vec4<f32>,    // rgb, alpha = strength
    rim: vec4<f32>,     // rgb, alpha = strength
};

@group(0) @binding(0) var<uniform> u: Uniforms;

const LIGHT: vec2<f32> = vec2<f32>(-0.70710678, -0.70710678);

// Fullscreen triangle, no vertex buffer needed.
@vertex
fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let x = f32((i << 1u) & 2u);
    let y = f32(i & 2u);
    return vec4<f32>(x * 2.0 - 1.0, 1.0 - y * 2.0, 0.0, 1.0);
}

fn orb(c: vec3<f32>, p: vec2<f32>, ox: f32, oy: f32, radius: f32, col: vec3<f32>) -> vec3<f32> {
    let drift = 0.03 * sin(u.screen.z * 0.6 + oy * 5.0);
    let d = p - vec2<f32>((ox + drift) * u.screen.x, oy * u.screen.y);
    let r = radius * u.screen.y;
    let m = 1.0 - smoothstep(r - 3.0, r + 3.0, length(d));
    return mix(c, col, m);
}

fn background(p: vec2<f32>) -> vec3<f32> {
    let uv = p / u.screen.xy;
    var c = vec3<f32>(
        0.08 + 0.30 * uv.x,
        0.07 + 0.22 * uv.y,
        0.30 + 0.20 * (0.5 - 0.5 * sin(uv.x * 3.0 + uv.y * 2.0)),
    );
    let stripe = (sin(p.x * 0.045 + p.y * 0.03) * 0.5 + 0.5) * 0.07;
    c += vec3<f32>(stripe, stripe * 0.6, stripe);

    c = orb(c, p, 0.22, 0.32, 0.16, vec3<f32>(1.0, 0.45, 0.15));
    c = orb(c, p, 0.78, 0.62, 0.14, vec3<f32>(0.10, 0.85, 0.95));
    c = orb(c, p, 0.52, 0.86, 0.12, vec3<f32>(0.95, 0.20, 0.70));

    let cell = 48.0;
    let gx = p.x % cell;
    let gy = p.y % cell;
    let line_dist = min(min(gx, cell - gx), min(gy, cell - gy));
    let grid = (1.0 - smoothstep(0.0, 1.2, line_dist)) * 0.18;
    return clamp(c + vec3<f32>(grid), vec3<f32>(0.0), vec3<f32>(1.0));
}

// Signed distance to the rounded panel (negative inside).
fn sdf(p: vec2<f32>) -> f32 {
    let r = u.shape.x;
    let q = abs(p - u.panel.xy) - (u.panel.zw - vec2<f32>(r));
    let o = max(q, vec2<f32>(0.0));
    return length(o) + min(max(q.x, q.y), 0.0) - r;
}

// Outward unit normal of the SDF.
fn gradient(p: vec2<f32>) -> vec2<f32> {
    let e = 0.75;
    let g = vec2<f32>(
        sdf(p + vec2<f32>(e, 0.0)) - sdf(p - vec2<f32>(e, 0.0)),
        sdf(p + vec2<f32>(0.0, e)) - sdf(p - vec2<f32>(0.0, e)),
    );
    return g / max(length(g), 1e-6);
}

// 3x3 blur of the backdrop, sampled at the displaced position.
// k scales the displacement for dispersion (one call per colour channel).
fn tap_avg(p: vec2<f32>, g: vec2<f32>, disp: f32, k: f32) -> vec3<f32> {
    let b = u.optics.x;
    let s = p - g * disp * k;
    var acc = background(s);
    acc += background(s + vec2<f32>(b, 0.0));
    acc += background(s + vec2<f32>(-b, 0.0));
    acc += background(s + vec2<f32>(0.0, b));
    acc += background(s + vec2<f32>(0.0, -b));
    acc += background(s + vec2<f32>(b, b));
    acc += background(s + vec2<f32>(-b, b));
    acc += background(s + vec2<f32>(b, -b));
    acc += background(s + vec2<f32>(-b, -b));
    return acc / 9.0;
}

@fragment
fn fs_main(@builtin(position) frag: vec4<f32>) -> @location(0) vec4<f32> {
    let p = frag.xy;
    var col = background(p);

    // Soft drop shadow below the panel.
    let shadow = 1.0 - smoothstep(-10.0, 40.0, sdf(p - vec2<f32>(0.0, 18.0)));
    col *= 1.0 - 0.35 * shadow;

    let d = sdf(p);
    let alpha = clamp(0.5 - d, 0.0, 1.0);
    if (alpha > 0.0) {
        let g = gradient(p);

        // 0 at the edge, 1 at the inner end of the bevel.
        let s = clamp(-d / u.shape.y, 0.0, 1.0);
        let f = sqrt(max(1.0 - (1.0 - s) * (1.0 - s), 0.0));
        let disp = u.shape.z * (1.0 - f);
        let disp_k = u.shape.w;

        var glass = vec3<f32>(
            tap_avg(p, g, disp, 1.0 - disp_k).r,
            tap_avg(p, g, disp, 1.0).g,
            tap_avg(p, g, disp, 1.0 + disp_k).b,
        );
        glass = glass * (1.0 - u.tint.a) + u.tint.rgb * u.tint.a;

        let dl = dot(g, LIGHT);
        let facing = max(dl, 0.0);
        let away = max(-dl, 0.0);
        let fi = 1.0 - f;
        let glow = fi * fi * fi * facing * 0.6;
        let band = 1.0 - smoothstep(0.0, 2.0, -d);
        let spec = band * facing * facing * u.optics.y;
        let shade = band * away * 0.35;
        glass = (glass + u.rim.rgb * u.rim.a * (glow + spec)) * (1.0 - shade);

        col = mix(col, glass, alpha);
    }
    return vec4<f32>(clamp(col, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}
