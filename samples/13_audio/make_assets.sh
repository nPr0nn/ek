#!/usr/bin/env bash
# Makes sample 13's sounds with ffmpeg's expression generator (no recorded
# audio, nothing downloaded), then out/tools/ek_audioconv for the QOA one.
#   samples/13_audio/make_assets.sh   (after ./build tools)
set -euo pipefail
cd "$(dirname "$0")"
D=data
mkdir -p "$D"
ff() { ffmpeg -hide_banner -loglevel error -y "$@"; }

# A jump: a rising chirp that decays. 16-bit WAV.
ff -f lavfi -i "aevalsrc=0.6*sin(2*PI*(300*t+1200*t*t))*exp(-9*t):s=44100:d=0.3" -c:a pcm_s16le "$D/jump.wav"

# A coin: two notes (B5, E6). Made as WAV, shipped as QOA.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ff -f lavfi -i "aevalsrc=0.5*sin(2*PI*if(lt(t\,0.07)\,988\,1319)*t)*exp(-5*t):s=44100:d=0.45" -c:a pcm_s16le "$tmp/coin.wav"
../../out/tools/ek_audioconv "$tmp/coin.wav" "$D/coin.qoa"

# Music: 16 s that loop seamlessly. 120 BPM, Am F C G, a triangle arpeggio in
# sixteenths (left of centre) over a bass in eighths (right). Ogg Vorbis, streamed.
c="mod(floor(t/2)\,4)"   # the chord
s="mod(floor(t*8)\,4)"   # the arpeggio step
pick() { # pick a b c d: the value for chords 0..3
  echo "if(eq($c\,0)\,$1\,if(eq($c\,1)\,$2\,if(eq($c\,2)\,$3\,$4)))"
}
step() { # step a b c d: the value for steps 0..3
  echo "if(eq($s\,0)\,$1\,if(eq($s\,1)\,$2\,if(eq($s\,2)\,$3\,$4)))"
}
arp="$(step "$(pick 440 349.23 523.25 392)" "$(pick 523.25 440 659.25 493.88)" "$(pick 659.25 523.25 783.99 587.33)" "$(pick 880 698.46 1046.5 783.99)")"
bass="$(pick 110 87.31 130.81 98)"
lead="0.16*asin(sin(2*PI*($arp)*t))*exp(-18*mod(t\,0.125))"
low="0.22*sin(2*PI*($bass)*t)*(0.6+0.4*exp(-10*mod(t\,0.25)))"
ff -f lavfi -i "aevalsrc=0.8*($lead)+0.45*($low)|0.45*($lead)+0.8*($low):s=44100:d=16" -c:a libvorbis -q:a 4 "$D/music.ogg"
ls -l "$D"
