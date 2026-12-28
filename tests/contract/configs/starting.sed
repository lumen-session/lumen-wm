# The shelf, and keys that start applications (cases with the "starting"
# configuration): one of applications/, one that fails, and a command that is
# no application's.
/<shelf>/,/<\/shelf>/s|<enabled>no<|<enabled>yes<|
s|<material>theme<|<material>dark<|
s|^ *<keyboard>|&\
  <keybind key="W-F9"><action name="Execute"><command>sleep 60</command></action></keybind>\
  <keybind key="W-F8"><action name="Execute"><command>sleep 61</command></action></keybind>|
