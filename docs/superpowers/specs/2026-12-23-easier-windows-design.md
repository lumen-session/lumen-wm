# Windows that are easier to handle with the mouse

Date: 2026-12-23. Approved in conversation, except **Shared edges** below, which changed after reading the code.

## Why

The title bar buttons are 12 px with a 6 px drawing, the border to resize by is 3 px, and dragging a window to a side
does nothing. On a 3440x1440 monitor that means aiming. The user wants to handle windows with less aiming, and to
adjust it in Settings, not by editing files.

## What

1. **Button size.** `<theme><buttonSize>`: 0 (default) follows the title's font, as today; Settings offers Small (0),
   Medium (18) and Large (24). The drawing is half the button, redrawn at that size, not stretched. The title bar grows
   to fit: from 28 to about 40 px at 24. The space around a button in the title bar counts as the button.
2. **Resize margin.** `<resize><margin>`, 8 px by default, 0 to 32, 0 for none: an invisible strip outside the frame
   that resizes, with the matching cursor. The visible border does not change.
3. **Drag to the sides.** `<snap><edges>`, on by default. The left or right edge of a monitor gives that half, its top
   and bottom fifths the quarter. A preview shows first; dragged away, the window gets its size back. On portrait
   monitors, where the layouts are stacked, the upper part of either side gives the upper half and the lower part the
   lower half.

All three apply at once on reconfigure and have a control in Settings.

**Shared edges.** The first idea was to ignore edges that join two monitors. The user's main monitor has a monitor on
both sides, so it would never have worked there. Instead, on a shared edge the preview shows only after the pointer
rests 300 ms within 24 px of it; crossing without stopping does nothing.

## Not in it

- Windows that draw their own buttons (Chrome, GTK header bars) keep theirs.
- No CPU work: the window manager uses 0.6 % and 40 MB.
- With default settings the buttons look exactly as before.

## Approaches

- **Buttons:** a bigger title font (rejected: the drawing stays 6 px and the text grows too), `.xbm` files in each theme
  (rejected: every theme, every size), or a size in rc.xml with drawings made in code (**picked**).
- **Margin:** a wider border (rejected: visible), an area inside the client (rejected: covers scroll bars), or an
  input-only window right below the frame (**picked**; KWin and Mutter do the same).
- **Sides:** key bindings only (already there), or extending `snap.c`, which has the preview, gap and restore
  (**picked**).

## Left to the builder

Names of internal functions, and how the drawings of the less used buttons (shade, all desktops) scale.
