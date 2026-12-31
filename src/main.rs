//! hyprglass — liquid-glass demo driven by a hyprlang config.
//!
//! Usage:
//!   hyprglass [CONFIG] [--out DIR] [--frames N] [--fps F] [--size WxH]
//!
//! Renders N frames of the animated glass panel to DIR/frame_NNNN.png.
//! With the default `--frames 1` you get a single still image.

mod config;
mod glass;
mod png;

use std::error::Error;
use std::path::PathBuf;
use std::{env, fs, process};

const DEFAULT_CONFIG: &str = include_str!("../examples/hyprglass.conf");

struct Args {
    config: Option<PathBuf>,
    out: PathBuf,
    frames: u32,
    fps: f32,
    size: Option<(usize, usize)>,
}

fn usage() -> &'static str {
    "usage: hyprglass [CONFIG] [--out DIR] [--frames N] [--fps F] [--size WxH]"
}

fn parse_args() -> Result<Args, String> {
    let mut args = Args {
        config: None,
        out: PathBuf::from("frames"),
        frames: 1,
        fps: 30.0,
        size: None,
    };
    let mut it = env::args().skip(1);
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "--out" => {
                args.out = PathBuf::from(it.next().ok_or("--out needs a directory")?);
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

    fs::create_dir_all(&args.out)?;
    for i in 0..args.frames {
        let t = i as f32 / args.fps;
        let rgb = glass::render(&params, w, h, t);
        let path = args.out.join(format!("frame_{i:04}.png"));
        fs::write(&path, png::encode_rgb(w as u32, h as u32, &rgb))?;
        println!("wrote {}", path.display());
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
