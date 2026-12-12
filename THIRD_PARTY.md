# 依存しているもの

Skulpit は AGPLv3 で公開します。依存は、AGPLv3 と両立し、再配布できるものだけを使います。

| 名前 | 用途 | ライセンス | 配布物に含むか |
|---|---|---|---|
| Catch2 v3 | テスト | BSL-1.0 | 含まない（テストだけ） |
| dr_wav（dr_libs） | WAV の読み書き（CLI とテスト） | Public Domain / MIT-0 | CLI に含む |

FFT は自前で実装しています（外部の FFT ライブラリは使っていません）。

| 名前 | 用途 | ライセンス | 配布物に含むか |
|---|---|---|---|
| ONNX Runtime 1.32.0（CPU 版） | 学習済みモデルの推論 | MIT | 含む（onnxruntime.dll） |
| SwiftF0（lars76/swift-f0） | ピッチ検出のモデル `models/swift_f0.onnx`（出力を 1 つ足したもの。重みは元のまま） | MIT（`models/swift_f0.LICENSE`） | 含む |

候補から外したもの：PESTO（LGPL-3.0。AGPLv3 とは両立するが、ほかの候補で足りたため見送り）、RMVPE・FCPE（MIT／Apache-2.0。重いか、ONNX の用意に手間がかかるため今回は見送り。比較は後で）。
| Signalsmith Stretch 1.4.0（と signalsmith-linear） | ピッチシフト | MIT | 含む（ヘッダーのみ） |
