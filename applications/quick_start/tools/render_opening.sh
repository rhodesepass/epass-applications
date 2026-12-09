#!/bin/sh
# EPASS_FONTS_DIR 指向设备字体目录，参数为宿主机的 quick_start_preview。
set -eu
preview=$(realpath "${1:?需要 quick_start_preview 路径}")
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT

"$preview" "$work" 720 1280 opening -1 60
# 教学内容来自当前设备；视频只编码到交接前的最后一帧。
ffmpeg -hide_banner -loglevel error -framerate 60 -pattern_type glob \
    -i "$work/frame-*.png" -frames:v 144 -c:v libx264 -pix_fmt yuv420p \
    -profile:v high -level:v 3.2 -preset medium -refs 1 -bf 0 -g 60 \
    -crf 17 -maxrate 3M -bufsize 500k -movflags +faststart "$work/welcome.mp4"
mv "$work/welcome.mp4" assets/d1s/welcome.mp4
