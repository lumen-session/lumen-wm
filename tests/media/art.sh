#!/bin/bash
# Test lumen-media's covers: the address of one comes from whatever plays, a web
# page included, so only the picture formats players use reach ImageMagick.
#
#   tests/media/art.sh [PREFIX]
#
# PREFIX is where Lumen is installed (default /usr/local). Needs ImageMagick.
set -u
PREFIX=${1:-/usr/local}
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
export HOME=$WORK/home XDG_CACHE_HOME=$WORK/cache PATH=$WORK/bin:$PATH
mkdir -p "$HOME" "$WORK/bin"

n=0
fails=0
ok() {
    n=$((n + 1))
    if [ "$1" = 0 ]; then echo "ok $n - $2"
    else echo "not ok $n - $2"; fails=$((fails + 1)); fi
}
cat >"$WORK/bin/playerctl" <<END
#!/bin/sh
case "\$*" in
"-a status"*) echo "Playing probe" ;;
*"-p probe status") echo Playing ;;
*artUrl*) echo "file://\$(cat $WORK/art)" ;;
*) echo x ;;
esac
END
chmod +x "$WORK/bin/playerctl"

# the cover lumen-media ends up with for a file, if any
cover() {
    rm -rf "$XDG_CACHE_HOME"
    printf %s "$1" >"$WORK/art"
    "$PREFIX/bin/lumen-media" >/dev/null
    local i file=$XDG_CACHE_HOME/lumen-media/$(printf %s "file://$1" | md5sum | cut -d' ' -f1).png
    sleep 0.2
    for i in $(seq 50); do [ -e "$file.part" ] || break; sleep 0.1; done
    [ -s "$file" ]
}

for f in png jpg gif webp; do
    convert -size 32x32 xc:red "$WORK/cover.$f"
    cover "$WORK/cover.$f"; ok $? "a $f cover shows"
done
cat >"$WORK/cover.svg" <<'END'
<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32"/></svg>
END
! cover "$WORK/cover.svg"; ok $? "an SVG, a script for ImageMagick, is left alone"
cp "$WORK/cover.svg" "$WORK/lying.png"
! cover "$WORK/lying.png"; ok $? "whatever its name"
printf 'push graphic-context\nviewbox 0 0 32 32\nrectangle 0,0 31,31\npop graphic-context\n' >"$WORK/cover.mvg"
! cover "$WORK/cover.mvg"; ok $? "and an MVG drawing"
echo "1..$n"
[ "$fails" = 0 ]
