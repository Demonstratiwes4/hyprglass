# hyprglass
hyprlang liquid glass in rust

Demo of a liquid-glass panel (refraction, dispersion, blur, specular rim, flowing motion)
rendered in pure Rust with no external crates. The panel is configured with a
hyprlang-style file.

## Build

Requires a stable Rust toolchain (`rustup` / `cargo`).

```sh
cargo build --release
cargo test
```

## Run

```sh
# one still frame -> frames/frame_0000.png
cargo run --release

# 3 seconds at 30 fps, custom config and size
cargo run --release -- examples/hyprglass.conf --frames 90 --fps 30 --size 1280x720 --out frames

# turn the frames into a video (requires ffmpeg)
ffmpeg -framerate 30 -i frames/frame_%04d.png -pix_fmt yuv420p glass.mp4
```

## Config

See `examples/hyprglass.conf`. Supported syntax: `$var = value`, `section { }` blocks,
`key = value`, `#` comments, and `rgba(r,g,b,a)` colours.

## Status

- Implemented: hyprlang subset parser, glass renderer, animation, PNG output.
- Not yet implemented: a live native window (Wayland/X11 presentation) and interactive UI.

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

Note: the AppImage currently wraps the command-line renderer. It becomes a windowed
app once a native window is implemented.
