# lumen-wm

The window manager: a fork of Openbox for X11 and Wayland, with the shelf, snap layouts, tray and menus.

Part of [Lumen](https://github.com/lumen-session/lumen-session). Split out of `madkoding/lumen-wm`, with its history.

## Translucent themes

A theme with `window.opacity: 85` in its themerc (percent; Lumen-Glass) makes ordinary windows and dialogs
translucent, content included, with the compositor's effects behind them. Fullscreen windows stay opaque, and a
window that sets its own opacity keeps it. Settings has a slider for it.

## Build

```sh
meson setup build --prefix=$PREFIX && meson install -C build
```

## Test

At run time and in its tests it uses: [lumen-themes](https://github.com/lumen-session/lumen-themes), [lumen-compositor](https://github.com/lumen-session/lumen-compositor). From a checkout of
[lumen-session](https://github.com/lumen-session/lumen-session), with this repository in `components/lumen-wm`:

```sh
./fetch.sh && ./build.sh $PREFIX lumen-wm && ./test.sh $PREFIX lumen-wm
```

Design notes: [docs/design](docs/design).
