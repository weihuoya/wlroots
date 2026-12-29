# wlroots — Agent Guide

## Project Overview

wlroots is a C library of modular, composable, unopinionated building blocks
for writing Wayland compositors (MIT license). Current development version is
`0.21.0-dev`; the pkg-config and library name is `wlroots-<major>.<minor>`
(currently `wlroots-0.21`).

Main components:

- Backends that abstract display and input hardware (DRM/KMS, libinput, X11,
  Wayland, headless, plus a "multi" backend that combines several backends).
- Renderers with a 2D drawing API and buffer import (OpenGL ES 2, Vulkan,
  Pixman), plus allocators (GBM, udmabuf, SHM, DRM dumb).
- Implementations of core Wayland interfaces and many protocol extensions.
- Helpers such as `wlr_output_layout`, `wlr_cursor`, and `wlr_scene`.
- An Xwayland abstraction (X11 window management, sockets, selections).
- `tinywl`, a minimal example compositor intended as a learning resource.

See `docs/architecture.md` for the high-level architecture and
`docs/env_vars.md` for the supported `WLR_*` environment variables.

Public installed headers live in `include/wlr/` and use `#include <wlr/...>`.
Many are unstable and refuse to compile unless `-DWLR_USE_UNSTABLE` is passed,
which is the normal expectation for compositors using wlroots.

## Repository Layout

- `backend/` — backend abstraction (`backend.c`, `wlr_backend_autocreate`),
  with `drm/`, `libinput/`, `x11/`, `wayland/`, `headless/`, `multi/`, and
  `session/` subdirectories.
- `render/` — renderer/allocator core (textures, render passes, color, dmabuf,
  swapchain, DRM format sets), with `gles2/`, `vulkan/`, `pixman/`, and
  `allocator/` subdirectories.
- `types/` — protocol and core object implementations: `output/`, `seat/`,
  `data_device/`, `xdg_shell/`, `tablet_v2/`, `scene/`, `buffer/`, plus one
  `wlr_*.c` file per protocol/feature.
- `util/` — general helpers (box, matrix, region, log, fd, set, token, etc.).
- `include/wlr/` — public installed headers. `include/{backend,render,types,util,interfaces}`
  hold internal/private headers used by implementation and internal tests.
- `protocol/` — protocol code generation with `wayland-scanner`; pulls
  upstream XML from `wayland-protocols` (stable, staging, unstable) and local
  XML files in this directory.
- `xcursor/` — Xcursor loading and `wlr_xcursor_manager`.
- `xwayland/` — Xwayland integration (`xwm.c`, `shell.c`, `sockets.c`,
  selection handling).
- `examples/` — small compositor examples built when `-Dexamples=true`.
- `tinywl/` — minimal compositor; can be built via Meson when examples are
  enabled or standalone with its own `Makefile` using pkg-config.
- `test/` — assertion-based unit tests and benchmarks.
- `docs/` — architecture and environment-variable documentation.
- `subprojects/` — Meson wrap files for fallback dependencies. Note the
  project sets `wrap_mode=nodownload` by default.

## Build System and Dependencies

Build system: Meson (`>=1.3`) + Ninja. The project defaults to:

- C standard `c11`, or `c23,c11` when Meson >= 1.4 is used.
- `warning_level=2`, `werror=true`.
- `wrap_mode=nodownload`.
- Feature test macros include `-D_POSIX_C_SOURCE=200809L`, `-DWLR_USE_UNSTABLE`,
  `-DWLR_PRIVATE=`, and endianness defines.
- Extra warning flags include `-Wmissing-prototypes`, `-Wstrict-prototypes`,
  `-Wstrict-aliasing=2`, `-Wlogical-op`, `-Wimplicit-fallthrough=2`, and
  several others.

Required dependencies: `wayland-server >= 1.24.0`, `wayland-protocols >= 1.48`,
`libdrm >= 2.4.134`, `xkbcommon >= 1.8.0`, `pixman-1 >= 0.46.0`, `libm`,
`librt`, and `wayland-scanner` (native). Optional dependencies enable features:

- `egl`, `glesv2`, `gbm`, `glslang` — GLES2 renderer and GBM allocator.
- `vulkan >= 1.2.182`, `glslang` — Vulkan renderer.
- `libinput >= 1.19.0` — libinput backend.
- `libudev`, `libseat >= 0.2.0` — session support (required by DRM and
  libinput backends).
- `hwdata`, `libdisplay-info >= 0.2.0`, `libliftoff >= 0.4.0` — DRM backend.
- `lcms2` — ICC profile/color management support.
- `xwayland` and xcb libraries (`xcb`, `xcb-composite`, `xcb-ewmh`,
  `xcb-icccm`, `xcb-render`, `xcb-res`, `xcb-xfixes >= 1.15`, `xcb-shape`,
  optional `xcb-errors`) — Xwayland support.
- `libudev` and `xcb-*` for X11 backend (`xcb-dri3`, `xcb-present`,
  `xcb-renderutil`, `xcb-shm`, `xcb-xinput`, ...).

Meson options (`meson.options`):

- `backends` — array: `auto`, `drm`, `libinput`, `x11` (default `['auto']`).
- `renderers` — array: `auto`, `gles2`, `vulkan` (default `['auto']`);
  the Pixman renderer is always built.
- `allocators` — array: `auto`, `gbm`, `udmabuf` (default `['auto']`).
- `session`, `xwayland`, `icc-profile`, `libliftoff`, `xcb-errors` — feature
  options (`auto` by default).
- `examples` (boolean, default `true`), `tests` (boolean, default `true`).
- `icon_directory` — cursor lookup directory.

`auto` array entries are resolved according to Meson's `auto_features`
(`-Dauto_features=enabled|disabled`); individual features can be forced with
`-D<feature>=enabled|disabled`.

Build-time generated headers:

- `wlr/config.h` exposes `WLR_HAS_*` compile-time feature macros equivalent to
  pkg-config `have_*` variables (`include/wlr/config.h.in`).
- `wlr/version.h` exposes `WLR_VERSION_*` macros and runtime version getters.
- Internal `config.h` holds `HAVE_*` internal feature macros.

Symbol visibility is controlled by `wlroots.syms`: only `wlr_*` and `_wlr_*`
symbols are exported from the shared library. Generated protocol code is
produced by `wayland-scanner` (`private-code` and `server-header` into the
library; client headers generated on demand).

### Build and install commands

```
meson setup build/
ninja -C build/
meson test -C build --verbose
meson test -C build --benchmark --verbose
sudo ninja -C build/ install
```

CI-style configurations include:

```
meson setup build-gcc --fatal-meson-warnings --default-library=both \
    -Dauto_features=enabled --prefix /usr -Db_sanitize=address,undefined
meson setup build-clang --fatal-meson-warnings \
    -Dauto_features=enabled -Dc_std=c11
meson setup build --fatal-meson-warnings -Dauto_features=enabled \
    -Dallocators=gbm                     # FreeBSD CI
meson setup build --fatal-meson-warnings -Dauto_features=enabled \
    -Dxcb-errors=disabled -Dbuildtype=debugoptimized   # Alpine CI
meson setup build --reconfigure -Dauto_features=disabled && ninja -C build
```

Standalone tinywl build (after installing wlroots, requires the `wlroots-0.21`
pkg-config package, `wayland-server`, and `xkbcommon`):

```
cd tinywl
make
```

Local builds are allowed only when CI is unavailable, when troubleshooting CI
failures, or when explicitly requested by the user.

## Testing and Verification

Tests are plain C programs using `assert()` and a `main()` returning 0; there
is no external test framework. Each test's `main()` explicitly rejects builds
with `NDEBUG` defined, so tests must run with assertions enabled (avoid
`-Dbuildtype=release` or set `-Db_ndebug=false`).

Registered tests in `test/meson.build`:

- `box` (`test/test_box.c`) — links against public `wlroots`; tests
  `wlr_box_*` helpers. No display or GPU needed.
- `output` (`test/test_output.c`) — links against the internal static library;
  tests output rotation offload requirements, height limits, and pending
  transform/mode state resolution. No display or GPU needed.
- `scene` (`test/test_scene.c`) — links against the internal static library
  `lib_wlr_internal` (built from `lib_wlr` objects) to access private APIs such
  as `types/wlr_scene.h`; tests scene node extents, node visitation, and scale
  hints. No display or GPU needed.
- `vulkan_stage_buffer` (`test/test_vulkan_stage_buffer.c`) — only built when
  the Vulkan renderer is enabled; tests internal Vulkan stage buffer logic. No
  display or GPU needed.

Benchmarks in `test/meson.build` (each has a 30-second timeout):

- `scene` (`test/bench_scene.c`) — scene-tree workload.
- `render-pass` (`test/bench_render_pass.c`) — creates a headless backend and
  auto-selected renderer; requires an available renderer (for example via
  `WLR_RENDERER=...` or software rendering).

Verification procedure:

1. Configure a build with tests enabled and assertions active (e.g. default
   debug build or `-Dbuildtype=debugoptimized` with `-Db_ndebug=false`).
2. Build with `ninja -C build`.
3. Run `meson test -C build --verbose`; pass criteria: every test exits 0.
4. Optionally run `meson test -C build --benchmark --verbose`; pass criteria:
   both benchmarks complete within their 30-second timeout.

CI implementations live in `.builds/alpine.yml`, `.builds/archlinux.yml`, and
`.builds/freebsd.yml` and are invoked through `.gitlab-ci.yml`. In addition to
the builds above, CI builds tinywl with its Makefile and runs a DRM smoke test
using the vkms virtual driver and the Pixman renderer:

```
sudo modprobe vkms
udevadm settle
card="/dev/dri/$(ls /sys/devices/faux/vkms/drm/ | grep ^card)"
export WLR_BACKENDS=drm
export WLR_RENDERER=pixman
export WLR_DRM_DEVICES="$card"
export UBSAN_OPTIONS=halt_on_error=1
sudo chmod ugo+rw "$card"
sudo -E seatd-launch -- ./tinywl -s 'kill $PPID' || [ $? = 143 ]
```

Pass criteria: the tinywl process terminates with expected exit status 143
(SIGTERM) under the DRM/vkms setup, and all CI build/test tasks succeed.

## Code Style and Conventions

`CONTRIBUTING.md` is the canonical style guide. Key points:

- Write C11/POSIX-compatible code; avoid GNU extensions.
- `.editorconfig`: LF line endings, UTF-8, final newline, trailing whitespace
  trimmed, tab indentation (tab width 4), max line length 100 (XML uses
  2-space indentation).
- Brackets go on the same line, including functions. Always use braces for
  `if`/`while`/`for`, even for single statements.
- Indent with a single tab. Continuation lines add one tab; lines opening a new
  block (functions, `if`, `while`, etc.) use two tabs for continuations.
- Keep lines under 100 columns unless readability justifies breaking the rule.
- Names: global functions and types are prefixed `wlr_<submodule>_`. Static
  and file-local functions do not need the `wlr_` prefix. Include guards are
  the header's path relative to `include`, uppercased with invalid characters
  replaced by `_`.
- Construction/destruction naming:
  - `init`: initializes a pre-allocated object; must zero memory first.
  - `create`: allocates with `calloc()`, initializes, and returns a pointer.
  - `finish`: deinitializes an object; emits destroy signals and asserts that
    signal listener lists are empty.
  - `destroy`: deinitializes and frees; must accept `NULL`.
- Functions that do not return a value should return `bool` (`stdbool.h`) to
  indicate success/failure.
- Keep macros to a minimum; if used, keep them close to usage and `#undef`
  them afterwards.
- Documentation comments start with `/**` and end with `*/`. Cross-reference
  functions with `()`, and prefix types with `struct`, `union`, `enum`, or
  `typedef`. Use `// may be NULL`, `// enum bar` for bitfields, `// struct foo`
  for `wl_signal` data, and `// content.link` / `// container.list` for
  `wl_list`.
- Private fields in public structs are wrapped in `struct { ... } WLR_PRIVATE`.
  Within wlroots, `WLR_PRIVATE` is expanded to nothing via `-DWLR_PRIVATE=`.
- Safety: prefer `snprintf` and other bounded string functions; use
  `calloc(1, sizeof(*ptr))`; prefer `*ptr = (struct foo){0}` over `memset`;
  prefer struct assignment over `memcpy`.
- Wayland protocol rules:
  - One protocol generally maps to one file with a struct per interface.
  - Globals expose public constructors/destructors, store the `wl_global`,
    expose destroy signals, and track a `wl_display` destroy listener; the
    destructor emits destroy, removes the listener, destroys the global, then
    destroys the struct.
  - Resource object structs live in `wl_resource_get_data`; use a
    type-checking `*_from_resource()` helper with `assert(wl_resource_instance_of(...))`.
    Register a resource destroy handler and destroy the object struct only in
    that handler (except the documented destructor-request pattern).
  - For inert resources: destroy the object struct, set user data to `NULL`,
    ignore requests when NULL, and destroy the resource on the destructor
    request.
- Commits/MRs: wlroots keeps a linear "recipe" history of small, standalone
  commits. Subject line should be an imperative sentence of at most 50
  characters; separate body with a blank line and explain motivation,
  references, and subtleties. Merge requests should include a test plan and
  edge cases. Do not include local device information or local project
  environment details in commit messages.

## Runtime Architecture Notes

- Backends expose input devices (pointer, keyboard, touch, tablet, switch) and
  output devices. Input devices emit events for compositors to forward to
  clients; outputs present buffers and provide feedback such as presentation
  timestamps, and may support cursor overlays and basic 2D transforms.
- `wlr_backend_autocreate()` probes `WAYLAND_DISPLAY`/`_WAYLAND_DISPLAY` for
  the Wayland backend, then `DISPLAY` for the X11 backend, otherwise attempts
  DRM + libinput via a session. `WLR_BACKENDS` can force a comma-separated
  backend list (`libinput`, `drm`, `wayland`, `x11`, `headless`).
- Renderers import client buffers (CPU upload or DMA-BUF) into textures and
  provide render passes for drawing; compositors can implement custom
  renderers or use graphics APIs directly. `WLR_RENDERER` forces a renderer
  (`gles2`, `pixman`, `vulkan`).
- Protocol implementations cover plumbing interfaces (`wl_compositor`,
  `wl_surface`, `wl_seat`, `wl_shm`, linux-dmabuf, viewporter,
  presentation-time), shells (xdg-shell, layer-shell, Xwayland), and other
  extensions (xdg-activation, idle-inhibit, ext-idle-notify, and many more).
- `wlr_scene` provides a declarative scene graph; `wlr_output_layout` arranges
  outputs in physical space; `wlr_cursor` manages cursor position/image.
- `docs/env_vars.md` documents debugging and configuration environment
  variables (DRM, headless, Wayland/X11 backends, GLES2 renderer, scene debug
  options, etc.).

## Release and Deployment

- `meson install` installs the versioned library (`libwlroots-<major>.<minor>`),
  headers under `${includedir}/wlroots-<major>.<minor>/wlr`, and a pkg-config
  file named `wlroots-<major>.<minor>` exporting `have_*` feature variables.
- `release.sh` requires a non-`-dev` version in `meson.build` that is committed
  and bumped relative to the previous tag; it creates a signed Git tag, source
  archive plus GPG signature, pushes with tags, and creates a GitLab release
  (requires `git`, `meson`, `jq`, `gpg`, and `glab`).
- CI is configured for Alpine, Arch Linux, and FreeBSD via `.gitlab-ci.yml`
  and `.builds/*.yml`, including ASan/UBSan and Clang builds, test runs,
  tinywl smoke tests, and documentation generation via `gyosu` on Alpine.

## Security and Safety Practices

- The build treats warnings as errors and enables strict warnings.
- CI builds with AddressSanitizer and UndefinedBehaviorSanitizer; the DRM
  smoke test sets `UBSAN_OPTIONS=halt_on_error=1`.
- Public symbol export is restricted by `wlroots.syms`; unstable headers
  require `-DWLR_USE_UNSTABLE`.
- Follow the safety rules in `CONTRIBUTING.md` for bounds-checked string
  handling and memory initialization/copying.
- Issue reports should come from compositor users via the compositor's tracker
  first; the issue template asks not to report proprietary driver bugs or use
  the tracker for questions (use `#wlroots` on Libera Chat instead).
