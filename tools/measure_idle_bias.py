"""声の入っていない音（雑音と無音）で SwiftF0 が出す高さの偏りを測り、PitchPath.cpp の kIdleBias の表を出す。
使い方：python tools/measure_idle_bias.py models/swift_f0.onnx   （numpy・scipy・onnxruntime が必要）
"""
import sys

import numpy as np
import onnxruntime as ort
import scipy.signal as sg

s = ort.InferenceSession(sys.argv[1])
rng = np.random.default_rng(1)
acc = []
for kind in ("white", "pink", "lp5k", "zero"):
    for gain in (1e-4, 1e-3, 1e-2, 0.05, 0.2) if kind != "zero" else (0.0,):
        w = rng.standard_normal(16000 * 20)
        if kind == "pink":
            X = np.fft.rfft(w)
            X[1:] /= np.sqrt(np.arange(1, len(X)))
            w = np.fft.irfft(X)
            w /= w.std()
        if kind == "lp5k":
            b, a = sg.butter(6, 5000 / 8000)
            w = sg.lfilter(b, a, w)
        feed = {"audio": (gain * w)[None].astype(np.float32), "fmin": np.array(46.875, np.float32), "fmax": np.array(2093.75, np.float32)}
        z = s.run(["logits"], feed)[0][0][10:-10]
        z = np.exp(z - z.max(1, keepdims=True))
        acc.append((z / z.sum(1, keepdims=True)).mean(0))
bias = np.log(np.mean(acc, 0) + 2e-3)
bias -= bias.min()
for i in range(0, 95, 10):
    print("    " + ", ".join(f"{v:.2f}f" for v in bias[i : i + 10]) + ",")
