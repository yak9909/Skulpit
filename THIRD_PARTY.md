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
| Signalsmith Stretch 1.4.0（と signalsmith-linear） | ピッチシフト | MIT | 含む（ヘッダーのみ） |
| JUCE 9.0.7（と、付属の VST3 SDK など） | プラグインの外側 | AGPLv3（付属の部品は JUCE の `JUCE.spdx.json`） | 含む |
| WORLD（c794856） | 声の作り直し `core/src/WorldShifter.cpp`（CheapTrick・D4C・合成の計算を書き直して使用） | 修正 BSD（下に全文） | 含む |

候補から外したもの：PESTO（LGPL-3.0。AGPLv3 とは両立するが、ほかの候補で足りたため見送り）、RMVPE・FCPE（MIT／Apache-2.0。重いか、ONNX の用意に手間がかかるため今回は見送り。比較は後で）。

## WORLD のライセンス

```
WORLD: High-quality speech analysis,
manipulation and synthesis system
developed by M. Morise
http://www.kisc.meiji.ac.jp/~mmorise/world/english/

Copyright (c) 2010  M. Morise

All rights reserved.

Redistribution and use in source and binary forms, with or
without modification, are permitted provided that the following
conditions are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials provided
with the distribution.
- Neither the name of the M. Morise nor the names of its
contributors may be used to endorse or promote products derived
from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```
