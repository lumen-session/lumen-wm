# An equalizer in the volume's panel

Approved on 2026-12-23.

## Why

The sound of the output in use should be adjusted by ear, bass to treble, without another program.

## What it does

- In the volume's panel, below the outputs: "Equalizer" with a switch. Off, nothing else shows and the sound does not
  pass through it.
- On, four presets (Flat, Bass, Voice, Treble) and eight bands: 60, 150, 400, 1000, 2400, 5000, 10000 and 15000 Hz,
  from -12 to +12 dB in steps of 1. Drag or wheel to set one; a double click puts it at 0. It is heard at once.
- Each output has its own, kept between sessions. Changing the default output brings its own.
- What is boosted never clips: the whole is lowered by the highest point of the resulting curve.

## Not in it

Equalizing the microphone or one program, other bands, saved presets of one's own, outputs with more than two channels
(the section does not show for them: it would play surround as stereo), PulseAudio without PipeWire.

## Constraints

- The default output, its volume and the lists of outputs stay as they are, for Lumen and for other programs' keys.
- Lumen never waits for the sound server. If the filter dies, the sound goes on without it.
- No new build dependency (libpipewire is not one today).
- With PulseAudio, or without what it needs, the panel is the one of today.

## Approaches

1. **PipeWire's filter-chain, in a process Lumen starts, as a WirePlumber "smart filter"** - chosen. WirePlumber (0.5 or
   later) puts it between the programs and the output it is told, also for a program that was given that output by
   name: without a target those go past it. It is started again when the default output changes. What records the
   output's monitor gets the sound from before it. Changes go with `pw-cli`. Measured
   on a server of its own: the response is the computed one within 0.1 dB at every band.
2. EasyEffects: far more complete; one more program to install and keep open, outside the panel.
3. Linking libpipewire and filtering in the window manager: sound would stop with it, and it is a new dependency.

## How

- `openbox/equalizer-curve.c`: the numbers. The curve, how much to lower the whole, the presets, and the texts for
  PipeWire. No I/O.
- `openbox/equalizer.c`: which output has what, the file (`~/.local/share/lumen/equalizer.ini`), and the process.
  The process ends with Lumen, whatever way Lumen ends. It does not start while a filter with its name exists.
- `openbox/audio.c`: hides the filter from the outputs, tells whether it is there, and each output's channels.
- `openbox/volume-panel.c`: three more kinds of rows; `openbox/shelf.c` draws and handles them.
