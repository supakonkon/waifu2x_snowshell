"""RMBG-2.0のONNXを、vision.cppで動くGGUF（F16）に詰め替える。

使い方: python tools/rmbg2gguf.py bria-rmbg-2.0.onnx BiRefNet-F16.gguf RMBG-2.0-F16.gguf
RMBG-2.0はBiRefNetと同じ構造なので、BiRefNetのGGUFから名前と形を借り、重みだけを入れ替える。
必要なもの: numpy、onnx、gguf。重みのライセンスはCC BY-NC 4.0（非商用のみ）のまま変わらない。
"""
import sys

import numpy as np
import onnx
from gguf import GGMLQuantizationType, GGUFReader, GGUFWriter
from onnx import numpy_helper


def short(name):  # vision.cppのconvert.pyと同じ短縮
    for a, b in (("decoder_block", "block"), ("atrous_conv", "conv"), ("modulator_conv", "modulator"), ("offset_conv", "offset"), ("regular_conv", "conv")):
        name = name.replace(a, b)
    return name


def position_index(w=12):
    c = np.stack(np.meshgrid(np.arange(w), np.arange(w), indexing="ij")).reshape(2, -1)
    d = c[:, :, None] - c[:, None, :] + w - 1
    return d[0] * (2 * w - 1) + d[1]


source, template, output = sys.argv[1:]
constants = {i.name: i for i in onnx.load(source).graph.initializer}
weights = {short(k[6:]): k for k in constants if k.startswith("model.")}
index = position_index()


def find(name, shape):
    get = lambda k: numpy_helper.to_array(constants[k])
    layer = "/model/" + name.rsplit(".", 1)[0].replace("bb.", "bb/")  # ONNXの演算の名前
    for part in (".blocks.", ".attn", ".mlp", ".downsample"):
        layer = layer.replace(part, "/" + part[1:])
    layer = layer.replace("attn.", "attn/").replace("mlp.", "mlp/").replace("downsample.", "downsample/")
    if name.endswith("relative_position_bias_table"):  # 展開済みの表を、元の表に戻す
        full = get(layer + "/Unsqueeze_5_output_0")[0]
        table = np.zeros((529, full.shape[0]), np.float32)
        table[index] = full.transpose(1, 2, 0)
        assert np.array_equal(table[index].transpose(2, 0, 1), full), name
        return table
    if name.endswith(".bn.bias"):  # 正規化は畳み込みに含まれているので、偏りだけが残る
        return get(weights[name[:-len("bn.bias")] + "conv.bias" if name[:-len("bn.bias")] + "conv.bias" in weights else name[:-len("bn.bias")] + "conv.conv.bias"])
    if name.endswith(".bn.weight"):
        return np.ones(shape, np.float32)
    if name in weights:
        return get(weights[name])
    if layer + "/Transpose_output_0" in constants:  # 全結合の重みは転置されている
        return get(layer + "/Transpose_output_0").T
    return None


reader = GGUFReader(template)
writer = GGUFWriter(output, "birefnet")
writer.add_name("RMBG-2.0")
writer.add_license("cc-by-nc-4.0")
for key in ("birefnet.tensor_data_layout", "swin.config"):
    writer.add_string(key, reader.fields[key].contents())
for key in ("swin.embed_dim", "birefnet.image_size", "birefnet.image_multiple"):
    writer.add_int32(key, reader.fields[key].contents())
writer.add_quantization_version(2)
writer.add_file_type(1)
writer.add_array("birefnet.conv2d_weights", [int(x) for x in reader.fields["birefnet.conv2d_weights"].contents()])
unused, count = [], 0
for t in reader.tensors:
    shape = tuple(int(x) for x in reversed(t.shape))
    new = None if t.name.endswith("num_batches_tracked") else find(t.name, shape)
    if new is None:
        assert t.name.endswith("num_batches_tracked") or "conv_ms_spvn" in t.name or "gdt_convs_pred" in t.name, t.name
        unused.append(t.name)
        new = np.zeros(shape, np.float32)  # 学習のときだけ使う部分。推論では読まれない
    elif new.shape != shape and "patch_embed.proj.weight" in t.name:
        new = new.transpose(0, 2, 3, 1)
    assert new.shape == shape, (t.name, new.shape, shape)
    kind = np.float16 if t.tensor_type == GGMLQuantizationType.F16 else np.float32 if t.tensor_type == GGMLQuantizationType.F32 else t.data.dtype
    writer.add_tensor(t.name, np.ascontiguousarray(new.astype(kind)))
    count += 1
writer.write_header_to_file()
writer.write_kv_data_to_file()
writer.write_tensors_to_file()
writer.close()
print(f"{count} tensors, {len(unused)} unused")
