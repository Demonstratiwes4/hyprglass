//! hyprglass — liquid-glass demo app driven by a hyprlang config.
//!
//! Default: opens a native window with the animated glass panel.
//!   Drag mouse   move the glass
//!   Space        pause / resume the animation
//!   R            reset the position
//!   Esc          quit
//!
//! Export mode renders PNG frames without a window:
//!   hyprglass --export DIR [--frames N] [--fps F]

mod config;
mod glass;
mod png;

use minifb::{Key, MouseButton, MouseMode, Window, WindowOptions};
use std::error::Error;
use std::path::{Path, PathBuf};
use std::time::Instant;
use std::{env, fs, process};

const DEFAULT_CONFIG: &str = include_str!("../examples/hyprglass.conf");

struct Args {
    config: Option<PathBuf>,
    export: Option<PathBuf>,
    frames: u32,
    fps: f32,
    size: Option<(usize, usize)>,
}

fn usage() -> &'static str {
    "usage: hyprglass [CONFIG] [--size WxH] [--export DIR --frames N --fps F]\n\
     without --export a window opens. Controls: drag = move, Space = pause, R = reset, Esc = quit"
}

fn parse_args() -> Result<Args, String> {
    let mut args = Args {
        config: None,
        export: None,
        frames: 1,
        fps: 30.0,
        size: None,
    };
    let mut it = env::args().skip(1);
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "--export" => {
                args.export = Some(PathBuf::from(it.next().ok_or("--export needs a directory")?));
            }
            "--frames" => {
                let v = it.next().ok_or("--frames needs a number")?;
                args.frames = v.parse().map_err(|e| format!("--frames: {e}"))?;
            }
            "--fps" => {
                let v = it.next().ok_or("--fps needs a number")?;
                args.fps = v.parse().map_err(|e| format!("--fps: {e}"))?;
                if args.fps <= 0.0 {
                    return Err("--fps must be positive".into());
                }
            }
            "--size" => {
                let v = it.next().ok_or("--size needs WxH")?;
                let (w, h) = v.split_once('x').ok_or("--size expects WxH, e.g. 960x600")?;
                let w: usize = w.parse().map_err(|e| format!("--size width: {e}"))?;
                let h: usize = h.parse().map_err(|e| format!("--size height: {e}"))?;
                if w == 0 || h == 0 {
                    return Err("--size must be non-zero".into());
                }
                args.size = Some((w, h));
            }
            "-h" | "--help" => {
                println!("{}", usage());
                process::exit(0);
            }
            other if other.starts_with("--") => return Err(format!("unknown option {other}")),
            path => args.config = Some(PathBuf::from(path)),
        }
    }
    Ok(args)
}

fn run() -> Result<(), Box<dyn Error>> {
    let args = parse_args()?;

    let src = match &args.config {
        Some(path) => fs::read_to_string(path)?,
        None => DEFAULT_CONFIG.to_string(),
    };
    let cfg = config::Config::parse(&src)?;
    let params = glass::GlassParams::from_config(&cfg);

    let (w, h) = args.size.unwrap_or((
        cfg.u32_or("window.width", 960) as usize,
        cfg.u32_or("window.height", 600) as usize,
    ));

    match args.export {
        Some(dir) => export_frames(&params, w, h, &dir, args.frames, args.fps),
        None => run_window(&params, w, h),
    }
}

fn export_frames(
    params: &glass::GlassParams,
    w: usize,
    h: usize,
    dir: &Path,
    frames: u32,
    fps: f32,
) -> Result<(), Box<dyn Error>> {
    fs::create_dir_all(dir)?;
    for i in 0..frames {
        let t = i as f32 / fps;
        let rgb = glass::render(params, w, h, t, (0.0, 0.0));
        let path = dir.join(format!("frame_{i:04}.png"));
        fs::write(&path, png::encode_rgb(w as u32, h as u32, &rgb))?;
        println!("wrote {}", path.display());
    }
    Ok(())
}

/// Converts packed RGB8 into minifb's 0RGB u32 pixels.
fn pack_0rgb(rgb: &[u8], out: &mut [u32]) {
    for (px, c) in out.iter_mut().zip(rgb.chunks_exact(3)) {
        *px = ((c[0] as u32) << 16) | ((c[1] as u32) << 8) | (c[2] as u32);
    }
}

fn run_window(params: &glass::GlassParams, w: usize, h: usize) -> Result<(), Box<dyn Error>> {
    let mut window = Window::new("hyprglass", w, h, WindowOptions::default())
        .map_err(|e| format!("cannot open window: {e:?}"))?;
    window.set_target_fps(60);

    let mut buffer = vec![0u32; w * h];
    let mut offset = (0.0f32, 0.0f32);
    let mut last_mouse: Option<(f32, f32)> = None;
    let mut paused = false;
    let mut space_was_down = false;
    let mut t = 0.0f32;
    let mut last_instant = Instant::now();

    while window.is_open() && !window.is_key_down(Key::Escape) {
        let now = Instant::now();
        let dt = (now - last_instant).as_secs_f32().min(0.1);
        last_instant = now;
        if !paused {
            t += dt;
        }

        let space_down = window.is_key_down(Key::Space);
        if space_down && !space_was_down {
            paused = !paused;
        }
        space_was_down = space_down;

        if window.is_key_down(Key::R) {
            offset = (0.0, 0.0);
        }

        let mouse = window.get_mouse_pos(MouseMode::Clamp);
        if window.get_mouse_down(MouseButton::Left) {
            if let (Some(m), Some(prev)) = (mouse, last_mouse) {
                offset.0 += m.0 - prev.0;
                offset.1 += m.1 - prev.1;
            }
        }
        last_mouse = mouse;

        let rgb = glass::render(params, w, h, t, offset);
        pack_0rgb(&rgb, &mut buffer);
        window
            .update_with_buffer(&buffer, w, h)
            .map_err(|e| format!("window update failed: {e:?}"))?;
    }
    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!("hyprglass: {e}");
        eprintln!("{}", usage());
        process::exit(1);
    }
}
