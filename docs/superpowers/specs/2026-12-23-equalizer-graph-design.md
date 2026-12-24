# The equalizer: a graph, effects, and a level that is kept

Approved on 2026-12-23.

## Why

To see what the equalizer does to the sound, not only hear it; to have a few common effects at hand; and to raise a
band without all the rest going down with it.

## What it does

- **Graph**, over the presets, its columns over the bands: the sound before (grey), after (accent), and the curve.
  Live, only while the panel is open and the equalizer is on.
- **High pass** (80 Hz) and **Low pass** (8 kHz): a click turns each on or off, the wheel over it changes its frequency.
- **Stereo+** (wider), **Mono**, **Headphones** (some of each side in the other, low frequencies only): one of the three
  at most; a click on the one that is on turns it off.
- **Compare**: while held, the original sound, about as loud as the equalized one.
- **Level**: raising a band lowers the whole by how much louder it would be heard, not by the curve's highest point.
  A limiter takes the peaks that are still over. Lowering a band does not raise the others.
- All but Compare is kept for each output. Changes are heard without the sound stopping.
- On a low screen the graph goes first, then the effects, then the bands.

## Not in it

A compressor or night mode, one's own presets, effects on the microphone, a reading of the limiter.

## Constraints

- Those of `2026-12-23-equalizer-design.md`: no new dependency, never waits for the server, nothing over full scale.
- A PipeWire without the limiter's blocks still has the equalizer, with the level of before.

## Approaches

For the graph: **recording the filter's monitor with libpulse, that is linked already** - chosen; it is the sound from
before the filter, and what comes after is computed, as the curve is known. A process of its own: one more thing to
keep. EasyEffects: outside the panel.

For the peaks: **a limiter made of the filter-chain's own blocks** - chosen. LADSPA's or LV2's: a dependency that is
seldom installed. Lumen measuring and turning the gain: too late for a peak. Measured on a server of its own, every
band at +12 dB and nothing lowered: never over 0.98, 0.005 % of distortion on a full 60 Hz tone, under 1 % of a core,
5 ms of delay.

## How

- `equalizer-curve.c`: the settings of an output (`EqSettings`), the response with the passes, the loudness (pink
  noise, weighted as in BS.1770), and the texts for PipeWire. The filter is one stereo graph now.
- Limiter: the larger side's magnitude, its highest over 21 ms, let go slowly; the gain for it, averaged over 5 ms, on
  the sound 5 ms late. So the gain is already down when the peak comes. At most 9 dB are left to it: beyond that the
  whole is lowered.
- `equalizer-spectrum.c`: samples in, a level for each column before and after. No I/O.
- `audio.c`: the recording. `volume-panel.c`: the rows. `shelf.c`: drawing and input.
