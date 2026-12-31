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

## Hyprland plugin (whole-window glass)

`plugin/` and the root `Makefile` build `hyprglass.so`, a Hyprland plugin for v0.57.2.
It draws a soft refraction of the blurred backdrop behind each window, so the glass shows
through windows. The window content itself stays sharp.

Install with hyprpm (the plugin is built from source against your installed Hyprland headers):

```sh
hyprpm add https://github.com/Demonstratiwes4/hyprglass
hyprpm enable hyprglass
hyprpm reload
```

Requirements:

- Hyprland v0.57.2 (the plugin is tied to the exact version).
- Blur enabled: `decoration:blur:enabled = true`, otherwise there is no backdrop to refract.
- Windows must be translucent to show the glass. Set window opacity below 1 with a Hyprland
  window rule (`opacity`) or `decoration:active_opacity` / `decoration:inactive_opacity`.
  Opaque windows hide the glass completely.

Example for the Lua config (`~/.config/hypr/hyprland.lua`), the default in Hyprland 0.57.
Not tested here, check the option names against your Hyprland version:

```lua
hl.config({
    decoration = {
        active_opacity   = 0.85,
        inactive_opacity = 0.8,
        rounding         = 16,
        blur = { enabled = true },
    },
})
```

The plugin name is `hyprglass`. If another plugin with the same name is installed, unload it
first, because hyprpm and `hyprctl plugin load` may pick the wrong one.
