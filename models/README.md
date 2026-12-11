# models

- `swift_f0.onnx`：SwiftF0（https://github.com/lars76/swift-f0 、MIT）の `swift_f0/model.onnx` をそのまま置いたもの。ライセンス文は `swift_f0.LICENSE`。
  - 入力：`audio`（float、[1, N]、16 kHz モノ）、`fmin`・`fmax`（float のスカラー）
  - 出力：`pitch`・`confidence`（[1, N/256]。256 サンプル＝16 ms ごと）
  - 取り直す手順：`curl -L -o models/swift_f0.onnx https://raw.githubusercontent.com/lars76/swift-f0/HEAD/swift_f0/model.onnx`
