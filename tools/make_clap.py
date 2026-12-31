"""Synthesises the clap sounds, so nothing here is sampled from anyone else's work."""
import sys, wave
import numpy as np

RATE = 44100

def band(x, lo, hi):
    f = np.fft.rfft(x)
    hz = np.fft.rfftfreq(len(x), 1 / RATE)
    shape = 1 / (1 + (lo / np.maximum(hz, 1)) ** 4) / (1 + (hz / hi) ** 4)
    return np.fft.irfft(f * shape, len(x))

def clap(seed):
    r = np.random.default_rng(seed)
    n = int(RATE * 0.28)
    t = np.arange(n) / RATE
    tune = r.uniform(0.9, 1.12)
    out = np.zeros(n)
    def hit(at, gain, lo, hi, decay):
        s = int(at * RATE)
        env = np.zeros(n)
        env[s:] = np.exp(-(t[: n - s]) / decay) * np.minimum(1, t[: n - s] / 0.0004)
        x = band(r.standard_normal(n), lo * tune, hi * tune)
        out[:] += gain * env * x / np.abs(x).max()
    hit(0.000, 1.00, 1100, 7000, 0.0045)   # skin snap
    hit(0.0025, 0.55, 900, 4200, 0.0100)   # fingers landing a moment later
    hit(0.0005, 0.80, 350, 1300, 0.0160)   # air trapped between the palms
    hit(0.004, 0.10, 500, 3500, 0.0600)    # faint room tail
    out *= np.minimum(1, (n - np.arange(n)) / (RATE * 0.03))
    return np.tanh(out / np.abs(out).max() * 1.6) / np.tanh(1.6) * 0.92

for i in range(1, 4):
    a = (clap(40 + i) * 32767).astype("<i2")
    with wave.open(f"{sys.argv[1]}/clap{i}.wav", "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE); w.writeframes(a.tobytes())
    f = np.abs(np.fft.rfft(a / 32767)); hz = np.fft.rfftfreq(len(a), 1 / RATE)
    e = np.cumsum((a / 32767.0) ** 2); e /= e[-1]
    print(i, "peak at %.1f ms" % (np.abs(a).argmax() / RATE * 1000), "90%% of energy within %.0f ms" % (np.searchsorted(e, .9) / RATE * 1000), "brightness %.0f Hz" % ((f**2 * hz).sum() / (f**2).sum()))
