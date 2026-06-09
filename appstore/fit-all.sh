#!/bin/sh
# Fit every raw screenshot in a platform folder to an EXACT App Store size.
# Drop device screenshots into appstore/screenshots/{iPhone,iPad,mac}/ then run:
#   appstore/fit-all.sh iphone     (or ipad / mac)
# Outputs to that folder's fitted/ subdir. A shot already at an accepted exact
# size is copied unchanged; otherwise it is scaled+padded (no crop, no alpha) to
# the accepted size matching its orientation. bg defaults to the app's dark
# backdrop; override with a 2nd arg (hex).
set -e
cd "$(dirname "$0")/.."
plat="$1"; bg="${2:-#15101f}"
case "$plat" in
    iphone) dir=appstore/screenshots/iPhone; port=1284x2778; land=2778x1284
            ok="1242x2688 2688x1242 1284x2778 2778x1284" ;;
    ipad)   dir=appstore/screenshots/iPad;   port=2048x2732; land=2732x2048
            ok="2064x2752 2752x2064 2048x2732 2732x2048" ;;
    mac)    dir=appstore/screenshots/mac;    port=2880x1800; land=2880x1800
            ok="1280x800 1440x900 2560x1600 2880x1800" ;;
    *) echo "usage: $0 <iphone|ipad|mac> [bg-hex]"; exit 2 ;;
esac
mkdir -p "$dir/fitted"
found=0
for f in "$dir"/*.png "$dir"/*.PNG "$dir"/*.jpg "$dir"/*.jpeg; do
    [ -f "$f" ] || continue
    found=1
    wh=$(magick identify -format '%wx%h' "$f")
    w="${wh%x*}"; h="${wh#*x}"
    out="$dir/fitted/$(basename "${f%.*}").png"
    case " $ok " in
        *" $wh "*)   # already exact — just strip alpha and copy
            magick "$f" -background "$bg" -alpha remove -alpha off \
                -colorspace sRGB -strip "PNG24:$out"
            echo "$out  ->  $wh  (exact, kept)" ;;
        *)
            if [ "$w" -ge "$h" ]; then t="$land"; else t="$port"; fi
            appstore/fit-screenshot.sh "$f" "$t" "$bg" "$out" ;;
    esac
done
[ "$found" = 1 ] || echo "no images in $dir (drop your device screenshots there first)"
