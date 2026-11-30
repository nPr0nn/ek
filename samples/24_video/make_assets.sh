#!/usr/bin/env bash
# Generates sample 24's demo clip (MPEG-1 video + 48 kHz stereo MP2 audio in
# MPEG-PS .mpg) procedurally with ffmpeg (no external assets or downloads).
#   samples/24_video/make_assets.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p data

# 640x360 @ 30 fps, 6 s: animated testsrc2 pattern (moving bars, grid, frame counter)
# paired with a 120 BPM harmonic arpeggio + 1 Hz chime for clear A/V sync checks.
c="mod(floor(t/1.5)\,4)"
s="mod(floor(t*8)\,4)"
pick() { echo "if(eq($c\,0)\,$1\,if(eq($c\,1)\,$2\,if(eq($c\,2)\,$3\,$4)))"; }
step() { echo "if(eq($s\,0)\,$1\,if(eq($s\,1)\,$2\,if(eq($s\,2)\,$3\,$4)))"; }
arp="$(step "$(pick 440 349.23 523.25 392)" \
            "$(pick 523.25 440 659.25 493.88)" \
            "$(pick 659.25 523.25 783.99 587.33)" \
            "$(pick 880 698.46 1046.5 783.99)")"
bass="$(pick 110 87.31 130.81 98)"
lead="0.22*sin(2*PI*($arp)*t)*exp(-14*mod(t\,0.125))"
low="0.20*sin(2*PI*($bass)*t)*(0.5+0.5*exp(-8*mod(t\,0.25)))"
tick="0.24*sin(2*PI*1760*t)*exp(-40*mod(t\,1.0))"

ffmpeg -hide_banner -loglevel error -y \
  -f lavfi -i "testsrc2=size=640x360:rate=30:duration=6" \
  -f lavfi -i "aevalsrc=0.8*($lead)+0.45*($low)+($tick)|0.45*($lead)+0.8*($low)+($tick):s=48000:d=6" \
  -c:v mpeg1video -b:v 800k -g 15 -bf 0 -pix_fmt yuv420p \
  -c:a mp2 -ar 48000 -ac 2 -b:a 192k \
  -f mpeg data/demo.mpg

ls -lh data/demo.mpg
