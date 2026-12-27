#!/bin/sh
# Builds swaylock with Lumen's look, lumen.patch: a clock and a field for the
# password, in place of the ring. How it locks and checks is swaylock's own.
#
#   desktop/swaylock/build.sh DIR    leaves DIR/swaylock
#
# lumen-swaylock uses it from LIBEXECDIR/lumen-wm/swaylock, and the
# distribution's swaylock without it or if it dies. Needs git, meson, and the
# headers of wayland, cairo, gdk-pixbuf, xkbcommon and PAM; MESONFLAGS go to
# meson.
set -e
OUT=${1:?usage: desktop/swaylock/build.sh DIR}
HERE=$(cd "$(dirname "$0")" && pwd)
COMMIT=a1cf39a
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
git clone -q --depth 1 --branch v1.8.2 "${SWAYLOCK_GIT:-https://github.com/swaywm/swaylock}" "$WORK/src"
cd "$WORK/src"
case $(git rev-parse HEAD) in
$COMMIT*) ;;
*) echo "swaylock's v1.8.2 isn't $COMMIT" >&2; exit 1 ;;
esac
git apply "$HERE/lumen.patch"
# not shadow: that one would have to be setuid
eval "meson setup ../build --prefix=/usr --sysconfdir=/etc --buildtype=release -Dpam=enabled -Dman-pages=disabled ${MESONFLAGS:-}" >/dev/null
DESTDIR=$WORK/to meson install -C ../build >/dev/null
install -m755 "$WORK/to/usr/bin/swaylock" "$OUT/swaylock"
