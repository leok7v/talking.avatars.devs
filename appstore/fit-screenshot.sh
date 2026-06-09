#!/bin/sh
# Fit a raw device/window screenshot to an EXACT App Store resolution.
# App Store rejects sizes that are even one pixel off and rejects alpha, so we
# scale the shot to fit inside the target box (preserving aspect, no crop), then
# pad it — centered — to the exact W×H on an opaque background, flattening any
# transparency (e.g. a macOS window-capture shadow) onto that background.
#
#   appstore/fit-screenshot.sh <input.png> <WxH> [bg-hex] [out.png]
#   appstore/fit-screenshot.sh shot.png 2880x1800            # -> shot.fit.png
#   appstore/fit-screenshot.sh shot.png 1284x2778 "#15101f"  # custom background
#
# Accepted sizes (use one of these exactly):
#   iPhone 6.5":  1242x2688  2688x1242  1284x2778  2778x1284
#   iPad 13":     2064x2752  2752x2064  2048x2732  2732x2048
#   Mac:          1280x800   1440x900   2560x1600  2880x1800
set -e
in="$1"; size="$2"; bg="${3:-#15101f}"
out="${4:-${in%.*}.fit.png}"
[ -n "$in" ] && [ -n "$size" ] || { sed -n '2,18p' "$0"; exit 2; }
W="${size%x*}"; H="${size#*x}"

magick "$in" -background "$bg" -alpha remove -alpha off \
    -resize "${W}x${H}" \
    -gravity center -extent "${W}x${H}" \
    -colorspace sRGB -strip "PNG24:$out"

got=$(magick identify -format '%wx%h' "$out")
[ "$got" = "${W}x${H}" ] || { echo "FAILED: got $got, wanted ${W}x${H}" >&2; exit 1; }
echo "$out  ->  $got  (bg $bg, no alpha)"
