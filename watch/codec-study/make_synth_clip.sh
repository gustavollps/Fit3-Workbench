#!/bin/sh
# Synthetic 10 s stereo "music-like" test signal (ffmpeg lavfi only, no personal music), then the benchmark clip via make_clip.sh.
# Layers: a chord of detuned harmonic-rich tones with a slow chord change, a kick-like decaying sine every 0.5 s, rhythmic pink noise with a
# high-pass (hi-hat like, reaches the top bands so the fullband CELT path is exercised), a quiet white-noise bed and a rising sweep.
# It under-represents real music: no real transients/dynamics/stereo image, so measure with a real track too (make_clip.sh INPUT OUT).
# Usage: make_synth_clip.sh OUT_DIR   (writes OUT_DIR/synth.wav, clip96.opus, clip96.f3oc)
set -eu
out=$1; mkdir -p "$out"
h() { # harmonic-rich tone: h FREQ  (6 harmonics, 1/n amplitude)
  f=$1; printf 'sin(2*PI*%s*t)+0.5*sin(4*PI*%s*t)+0.33*sin(6*PI*%s*t)+0.25*sin(8*PI*%s*t)+0.2*sin(10*PI*%s*t)+0.16*sin(12*PI*%s*t)' "$f" "$f" "$f" "$f" "$f" "$f"
}
chord() { printf '0.07*(%s)+0.06*(%s)+0.05*(%s)' "$(h "$1")" "$(h "$2")" "$(h "$3")"; }
c1=$(chord 220 277.18 329.63); c2=$(chord 196 246.94 293.66)
ffmpeg -v error -y \
  -f lavfi -i "aevalsrc='if(lt(mod(t,4),2),$c1,$c2)|if(lt(mod(t,4),2),$c2,$c1)':s=48000:d=10" \
  -f lavfi -i "aevalsrc='0.5*sin(2*PI*(55+60*exp(-20*mod(t,0.5)))*t)*exp(-6*mod(t,0.5))':s=48000:d=10" \
  -f lavfi -i "anoisesrc=color=pink:amplitude=0.6:sample_rate=48000:duration=10:seed=7,highpass=f=4000,tremolo=f=8:d=1" \
  -f lavfi -i "anoisesrc=color=white:amplitude=0.02:sample_rate=48000:duration=10:seed=3" \
  -f lavfi -i "aevalsrc='0.08*sin(2*PI*(500+1800*t)*t)':s=48000:d=10" \
  -filter_complex "[0:a]aformat=channel_layouts=stereo[a];[1:a]pan=stereo|c0=0.8*c0|c1=0.8*c0[b];[2:a]pan=stereo|c0=0.35*c0|c1=0.2*c0,apulsator=hz=0.4[c];[3:a]pan=stereo|c0=c0|c1=c0[d];[4:a]pan=stereo|c0=c0|c1=0.6*c0[e];[a][b][c][d][e]amix=inputs=5:normalize=0,alimiter=limit=0.9[o]" \
  -map "[o]" -ar 48000 -ac 2 -c:a pcm_s16le "$out/synth.wav"
exec "$(dirname "$0")/make_clip.sh" "$out/synth.wav" "$out" 0
