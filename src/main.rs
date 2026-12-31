//! hyprglass — liquid-glass demo app driven by a hyprlang config.
//!
//! Default: opens a native window; the glass is drawn on the GPU (wgpu).
//!   Drag mouse   move the glass
//!   Space        pause / resume the animation
//!   R            reset the position
//!   Esc          quit
//!
//! Export mode renders PNG frames on the CPU, without a window:
//!   hyprglass --export DIR [--frames N] [--fps F]

mod config;
mod glass;
mod gpu;
mod png;

use std::error::Error;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Instant;
use std::{env, fs, process};

use winit::dpi::PhysicalSize;
use winit::event::{ElementState, Event, KeyEvent, MouseButton, WindowEvent};
use winit::event_loop::{ControlFlow, EventLoop};
use winit::keyboard::{KeyCode, PhysicalKey};
use winit::window::WindowBuilder;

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
        None => run_window(params, w, h),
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

fn run_window(params: glass::GlassParams, w: usize, h: usize) -> Result<(), Box<dyn Error>> {
    let event_loop = EventLoop::new()?;
    let window = Arc::new(
        WindowBuilder::new()
            .with_title("hyprglass")
            .with_inner_size(PhysicalSize::new(w as u32, h as u32))
            .build(&event_loop)?,
    );
    let mut gpu = gpu::Gpu::new(window.clone())?;

    let mut size = (w, h);
    let mut offset = (0.0f32, 0.0f32);
    let mut paused = false;
    let mut t = 0.0f32;
    let mut last = Instant::now();
    let mut dragging = false;
    let mut cursor = (0.0f32, 0.0f32);

    event_loop.run(move |event, elwt| {
        elwt.set_control_flow(ControlFlow::Poll);
        match event {
            Event::WindowEvent { event, .. } => match event {
                WindowEvent::CloseRequested => elwt.exit(),
                WindowEvent::Resized(new) => {
                    size = (new.width.max(1) as usize, new.height.max(1) as usize);
                    gpu.resize(new.width, new.height);
                }
                WindowEvent::KeyboardInput {
                    event:
                        KeyEvent {
                            physical_key: PhysicalKey::Code(code),
                            state: ElementState::Pressed,
                            repeat: false,
                            ..
                        },
                    ..
                } => match code {
                    KeyCode::Escape => elwt.exit(),
                    KeyCode::Space => paused = !paused,
                    KeyCode::KeyR => offset = (0.0, 0.0),
                    _ => {}
                },
                WindowEvent::MouseInput {
                    state,
                    button: MouseButton::Left,
                    ..
                } => dragging = state == ElementState::Pressed,
                WindowEvent::CursorMoved { position, .. } => {
                    let now = (position.x as f32, position.y as f32);
                    if dragging {
                        offset.0 += now.0 - cursor.0;
                        offset.1 += now.1 - cursor.1;
                    }
                    cursor = now;
                }
                WindowEvent::RedrawRequested => {
                    let instant = Instant::now();
                    if !paused {
                        t += (instant - last).as_secs_f32().min(0.1);
                    }
                    last = instant;

                    let scene = glass::scene(&params, size.0, size.1, t, offset);
                    match gpu.render(&scene) {
                        Ok(()) => {}
                        Err(wgpu::SurfaceError::Lost | wgpu::SurfaceError::Outdated) => {
                            gpu.resize(size.0 as u32, size.1 as u32);
                        }
                        Err(wgpu::SurfaceError::OutOfMemory) => elwt.exit(),
                        Err(e) => eprintln!("frame skipped: {e:?}"),
                    }
                }
                _ => {}
            },
            Event::AboutToWait => window.request_redraw(),
            _ => {}
        }
    })?;
    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!("hyprglass: {e}");
        eprintln!("{}", usage());
        process::exit(1);
    }
}
