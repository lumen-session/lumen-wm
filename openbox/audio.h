/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   audio.h for the Openbox window manager

   The sound server's outputs and inputs (PipeWire's or PulseAudio's, both
   speak its protocol), followed as they change. Nothing here waits for the
   server. Built without libpulse, there are never any.
*/

#ifndef __audio_h
#define __audio_h

#include <glib.h>

typedef enum {
    OB_AUDIO_OUTPUT,
    OB_AUDIO_INPUT
} ObAudioKind;

typedef struct {
    gchar    *name;      /* the server's, unique */
    gchar    *label;     /* for people */
    gint      volume;    /* per cent; over 100 when a program amplifies it */
    gboolean  muted;
    gint      channels;
    gboolean  filter;    /* it is one itself, that plays on another */
} ObAudioDevice;

/* Connect, and again whenever the server goes. changed is called after
   anything below may answer something else. */
void audio_startup(void (*changed)(void));
void audio_shutdown(void);

/* The server answered and its devices are known */
gboolean audio_ready(void);
/* It is there, and will answer */
gboolean audio_waiting(void);

guint                audio_count(ObAudioKind kind);
const ObAudioDevice *audio_nth(ObAudioKind kind, guint n);
/* The place of the default one, or -1 */
gint                 audio_chosen(ObAudioKind kind);
const ObAudioDevice *audio_default(ObAudioKind kind);

/* Of the default device. They show at once; the server is told as fast as it
   answers. */
void audio_set_volume(ObAudioKind kind, gint percent);
void audio_toggle_mute(ObAudioKind kind);

/* An output takes what plays with it, and what is remembered with another one
   as soon as it plays */
void audio_set_default(ObAudioKind kind, guint n);

/* The server is PipeWire */
gboolean audio_pipewire(void);
/* It has the equalizer's filter, that is not among the outputs */
gboolean audio_filter(void);
/* What comes into the equalizer's filter, whenever there is one, as pairs of
   the left and the right side at 48000 a second. NULL: no more. */
void audio_listen(void (*heard)(const gfloat *samples, guint frames));

#endif
