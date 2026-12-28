# Glass: a translucent window theme

## Intent
The compositor's glass (blur, refraction, ripple) is only drawn behind what is
translucent, and today's window themes are opaque. A theme that makes the whole
window translucent lets those effects be seen on every ordinary window.

## Goals
- A "Glass" theme in Settings > Appearance > Window theme.
- "Window opacity" control, shown only with Glass: 50-100 %, default 85 %.
- With it, normal windows and dialogs are translucent, content included, with
  the compositor's effects behind them; on X11 and on the Wayland session.
- Choosing another theme makes them opaque again.

## Non-goals
- Menus, shelf and popups do not change.
- Making only the frame translucent (rejected by the user).

## Constraints
- Fullscreen windows stay opaque.
- A window that sets its own opacity keeps it.

## Approaches
1. Chosen: the theme carries its opacity; Lumen applies it to each window and
   marks it as glass; one picom.conf rule, added by Settings, blurs marked windows.
2. Rejected: only picom.conf rules; the file would be rewritten on every change
   of theme or opacity.

## Found while planning
- On Wayland no picom runs: Lumen draws the glass behind marked windows itself,
  and no picom.conf rule is involved there.
- Native Wayland windows cannot ask for an opacity of their own.
- Settings and themes live in other repositories of lumen-session.

## Left to the builder
Names of the themerc key and the mark, colours of the theme, how Settings edits
picom.conf.
