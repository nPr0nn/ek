# Checks a 16-bit stereo WAV's loudness over time ranges, for audio automation:
#   python3 -I wav_levels.py file.wav start:end:silent|sounding|loud ...
# silent: RMS under 0.003; sounding: RMS over 0.01; loud: RMS over 0.05. Exit status: the ranges that failed.
import math, struct, sys, wave

w = wave.open(sys.argv[1])
rate, n = w.getframerate(), w.getnframes()
samples = struct.unpack('<%dh' % (n * w.getnchannels()), w.readframes(n))
failed = 0
for spec in sys.argv[2:]:
    start, end, want = spec.split(':')
    a, b = int(float(start) * rate) * 2, int(float(end) * rate) * 2
    seg = samples[a:b]
    rms = math.sqrt(sum(x * x for x in seg) / max(len(seg), 1)) / 32768
    ok = rms < 0.003 if want == 'silent' else rms > (0.01 if want == 'sounding' else 0.05)
    print(f"{spec}: rms {rms:.4f} {'ok' if ok else 'FAIL'}")
    failed += not ok
sys.exit(failed)
