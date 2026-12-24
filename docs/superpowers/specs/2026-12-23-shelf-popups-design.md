# Popups of the weather and of the music

**Why.** The islands have room for a line or two. Resting the pointer on one
should tell the rest, without a click.

**What.** As the windows of a tile: after a moment on the island a card shows
over it, and goes when the pointer leaves both. `<previews>no</previews>` turns
these off too. A card does not take the focus nor the keyboard.

- **Weather**: now and its facts, the next hours, the days. The command of the
  island prints them after an empty line, one a line: `fact|name|value`,
  `hour|name|temperature|icon`, `day|name|icon|lowest|highest|rain`,
  `foot|text`. A command that prints none has no card.
- **Music**: cover, title, artist, album, how far it is, the island's three
  buttons, and what plays next. A click there plays it.

**Approaches.**
1. Everything from the island's commands. Simple, but a list and a position
   every half a second would start many processes.
2. The weather from its command, and the player over D-Bus (MPRIS), asked only
   while the card is open. **Chosen**: the player tells of its changes.
3. Another program for the cards. It could not follow the shelf.

**Which player.** The one whose title is the island's, and that plays; so the
card is of what the island shows, whatever its command chose.

**The list** is MPRIS's TrackList, which is optional. VLC has it and browsers
do not: then the card has all but the list.

**Limits.** 100 tracks from the one that plays; six at a time, the wheel for
the rest. Nothing waits on D-Bus: every call is asynchronous, and is dropped
when the card closes.
