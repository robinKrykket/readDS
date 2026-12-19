"""Two mirrored HOME-menu chimes: the same phrase played upward and downward."""
import sys, wave
import numpy as np

SR = 32000
LEN = 2.8                                   # bannertool wants under 3 seconds
STEP = 0.14
# D minor 9 arpeggio, low to high (Hz from MIDI)
NOTES = [38, 45, 50, 53, 57, 60, 64, 69, 74]


def hz(m): return 440.0 * 2 ** ((m - 69) / 12)


def saw(f, n, detune=0.0):
    t = np.arange(n) / SR
    out = np.zeros(n)
    f = f * 2 ** (detune / 1200)
    k = 1
    while k * f < 11000:
        out += np.sin(2 * np.pi * k * f * t) / k
        k += 1
    return out * 0.6


def lowpass(x, cutoff):
    """One-pole low-pass, run twice, with a per-sample cutoff."""
    a = 1 - np.exp(-2 * np.pi * cutoff / SR)
    for _ in range(2):
        y = np.empty_like(x); s = 0.0
        for i in range(len(x)):
            s += a[i] * (x[i] - s); y[i] = s
        x = y
    return x


def voice(midi, dur, bright):
    n = int(dur * SR)
    t = np.arange(n) / SR
    f = hz(midi)
    x = saw(f, n, -9) + saw(f, n, +9) + 0.5 * np.sign(np.sin(2 * np.pi * f / 2 * t)) * 0.35
    cutoff = 300 + bright * 5200 * np.exp(-t / 0.16) + bright * 700
    x = lowpass(x, cutoff)
    env = np.minimum(t / 0.004, 1.0) * np.exp(-t / (dur * 0.45))
    return x * env


def chime(order):
    n = int(LEN * SR)
    mix = np.zeros(n)
    last = len(order) - 1
    for i, m in enumerate(order):
        final = i == last
        dur = 1.3 if final else 0.34
        # the filter opens as the pitch climbs and closes as it falls
        bright = 0.25 + 0.75 * (m - NOTES[0]) / (NOTES[-1] - NOTES[0])
        v = voice(m, dur, bright) * (1.0 if final else 0.8)
        if final:                                    # land on an octave-doubled note
            v += (0.5 if m < 60 else 0.3) * voice(m + 12, dur, bright)
        s = int(i * STEP * SR)
        mix[s:s + len(v)] += v[:n - s]
    # stereo ping-pong echo
    L = mix.copy(); R = mix.copy()
    d = int(STEP * 1.5 * SR)
    for k, g in enumerate((0.38, 0.22, 0.12, 0.06), start=1):
        tgt = R if k % 2 else L
        tgt[k * d:] += mix[:n - k * d] * g
    st = np.stack([L, R], axis=1)
    st = np.tanh(st * 1.6) / np.tanh(1.6)            # a little drive
    q = 2 ** 9                                       # light bit-crush for grit
    st = np.round(st * q) / q
    fade = np.minimum(1.0, (LEN - np.arange(n) / SR) / 0.35)[:, None]
    st = st * fade
    return st / np.abs(st).max() * 0.82


def save(path, st):
    w = wave.open(path, 'wb')
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR)
    w.writeframes((st * 32767).astype('<i2').tobytes()); w.close()


if __name__ == '__main__':
    save(sys.argv[1], chime(NOTES))            # readDS: low to high
    save(sys.argv[2], chime(NOTES[::-1]))      # StreetCast: high to low
