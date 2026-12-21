# CLAUDE.md

- The window manager of Lumen (`lumen-session/lumen-wm`), based on Openbox. Source dirs, XML root nodes and X
  properties keep the Openbox names. Never target upstream Openbox.
- The core is moving behind `openbox/backend.h` (`docs/design/backends.md`): no new Xlib calls in core files.
- Everything else of the desktop lives in its own repository (see `lumen-session/lumen-session`).
- Commits and pull request titles are semantic (`feat(shelf): …`, `fix(menu): …`).
- Tests: `tests/run.sh PREFIX`; a new window manager behaviour gets a contract case first (`tests/contract/`).
