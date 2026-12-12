# models

- `swift_f0.onnx`：SwiftF0（https://github.com/lars76/swift-f0 、MIT）の `swift_f0/model.onnx`（0.3.0）に、出力 `logits` を 1 つ足したもの。重みと計算は元のまま。ライセンス文は `swift_f0.LICENSE`。
  - 入力：`audio`（float、[1, N]、16 kHz モノ）、`fmin`・`fmax`（float のスカラー）
  - 出力：`pitch`・`confidence`（[1, N/256]。256 サンプル＝16 ms ごと）、`logits`（[1, N/256, 95]。高さの分布。46.875〜2093.75 Hz を対数で 95 段に分けた、softmax の前の値）
  - 取り直す手順：`curl -L -o model.onnx https://raw.githubusercontent.com/lars76/swift-f0/HEAD/swift_f0/model.onnx` のあと `python tools/add_logits_output.py model.onnx models/swift_f0.onnx`
