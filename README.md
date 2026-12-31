# hyprglass
hyprlang liquid glass in rust

Demo of a liquid-glass panel (refraction, dispersion, blur, specular rim, flowing motion)
rendered in pure Rust with no external crates. The panel is configured with a
hyprlang-style file.

## Build

Requires a stable Rust toolchain (`rustup` / `cargo`).

```sh
cargo build --release
cargo test --release
```

## Run

```sh
cargo run --release                       # opens the glass window
cargo run --release -- examples/hyprglass.conf --size 1280x720
```

Controls: drag with the mouse to move the glass, `Space` pauses the animation,
`R` resets the position, `Esc` quits.

Export frames without a window:

```sh
cargo run --release -- --export frames --frames 90 --fps 30
ffmpeg -framerate 30 -i frames/frame_%04d.png -pix_fmt yuv420p glass.mp4
```

The window needs a GPU driver with Vulkan or OpenGL (on Linux, Mesa is enough).

## Config

See `examples/hyprglass.conf`. Supported syntax: `$var = value`, `section { }` blocks,
`key = value`, `#` comments, and `rgba(r,g,b,a)` colours.

## Status

- Native window (winit) with the glass drawn on the GPU (wgpu, WGSL shader), drag, pause and reset.
- Config from a hyprlang subset file; PNG frame export (CPU reference renderer).
- The GPU and CPU renderers implement the same math; keep `src/glass.wgsl` and `src/glass.rs` in sync.

## AppImage

`packaging/build-appimage.sh` builds a single-file Linux AppImage
(`dist/hyprglass-<version>-x86_64.AppImage`) from the release binary.

```sh
packaging/build-appimage.sh          # cargo build --release, then package
SKIP_CARGO=1 packaging/build-appimage.sh   # reuse an existing release binary
```

The script downloads `appimagetool` from the AppImage GitHub releases on first run
(or use `APPIMAGETOOL=/path/to/appimagetool`). Run the result with:

```sh
chmod +x dist/hyprglass-*.AppImage
./dist/hyprglass-*.AppImage examples/hyprglass.conf --frames 1
```

The AppImage opens the same glass window.
