#!/usr/bin/env sh
# Minimal Annex-B H.264 for host fake-console tests (WA_FAKE_H264).
# Needs ffmpeg with libx264 on PATH.
set -e
OUT="${1:-build-host/test.h264}"
mkdir -p "$(dirname "$OUT")"
ffmpeg -loglevel error -y -f lavfi -i "color=c=red:s=1920x1080:r=60:d=2" \
  -vf "drawbox=x=960:y=0:w=960:h=1080:color=blue:t=fill,drawbox=x=560:y=140:w=800:h=300:color=lime:t=fill" \
  -c:v libx264 -preset veryfast -bf 0 -pix_fmt yuv420p \
  -x264-params keyint=30:min-keyint=30:scenecut=0 -f h264 "$OUT"
echo "wrote $OUT ($(stat -c %s "$OUT" 2>/dev/null || stat -f %z "$OUT") bytes)"