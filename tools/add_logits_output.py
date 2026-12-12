"""SwiftF0 の model.onnx に、高さの分布（95 段、softmax の前）の出力 "logits" を足す。重みと計算は変えない。
使い方：python tools/add_logits_output.py <元の model.onnx> models/swift_f0.onnx   （onnx パッケージが必要）
"""
import sys

import onnx
from onnx import TensorProto, helper

m = onnx.load(sys.argv[1])
# 'v429' は、fmin・fmax で絞る前の分布 [1, frames, 95]（SwiftF0 0.3.0 のモデルでの名前）
assert any("v429" in n.output for n in m.graph.node) and not any(o.name == "logits" for o in m.graph.output)
m.graph.node.append(helper.make_node("Identity", ["v429"], ["logits"]))
m.graph.output.append(helper.make_tensor_value_info("logits", TensorProto.FLOAT, [1, "frames", 95]))
onnx.checker.check_model(m)
onnx.save(m, sys.argv[2])
