#!/usr/bin/env python3
"""AnimeSharpV4（RCAN版のONNX）を、realcugan-ncnn-vulkanで動くモデルに変換する。
使い方: tools/animesharpv4.py <2x-AnimeSharpV4_RCAN_fp16_op17.onnx> <出力フォルダー>
出力フォルダーに models-nose-animesharpv4/up2x-no-denoise.{param,bin} を作る。
確認した版: Python 3.13、onnx 1.24.0、numpy 2.5.5、pnnx 20261020、torch 2.16.0（pip install onnx numpy pnnx torch）"""
import hashlib, os, shutil, subprocess, sys, tempfile
import numpy as np, onnx
from onnx import TensorProto as T, numpy_helper as nh

SOURCE = '75af72e9a5bcb3bd948f5f41b177998a65309f4cb10ff3eb6e5b917de1f25f47'
RESULT = {'up2x-no-denoise.param': 'cce47a86dc4c14ef4bbb755d0d9b943e5e4c84657e3468b55dfd5f91884e8ca2',
          'up2x-no-denoise.bin': 'ee61e7fcce8d4fa9875939a3fe4a7541b88f23bb4c371617569a6f981bda8070'}


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def widen(source, target):
    """fp16の計算グラフを、重みの値はそのままfp32にする。"""
    model = onnx.load(source)

    def fix(t):
        if t.data_type == T.FLOAT16:
            t.CopyFrom(nh.from_array(nh.to_array(t).astype(np.float32), t.name))
    for t in model.graph.initializer:
        fix(t)
    for n in model.graph.node:
        for a in n.attribute:
            if a.type == onnx.AttributeProto.TENSOR:
                fix(a.t)
            if n.op_type == 'Cast' and a.name == 'to' and a.i == T.FLOAT16:
                a.i = T.FLOAT
    for v in [*model.graph.input, *model.graph.output, *model.graph.value_info]:
        if v.type.tensor_type.elem_type == T.FLOAT16:
            v.type.tensor_type.elem_type = T.FLOAT
    onnx.save(model, target)


def adapt(source, target):
    """公式ビルドにないClipをReLUに変え（上限はエンジンの後処理が丸める）、エンジンが足す余白36pxを切り落とす。"""
    with open(source) as f:
        lines = f.read().splitlines()
    layers, blobs = map(int, lines[1].split())
    lines[1] = f'{layers + 1} {blobs + 1}'
    old = 'convclip_200             1 1 2236 out0 0=3 1=3 -23310=2,0.0,1.0 11=3 12=1 13=1 14=1 2=1 3=1 4=1 5=1 6=1728 9=3'
    new = 'convclip_200             1 1 2236 full 0=3 1=3 11=3 12=1 13=1 14=1 2=1 3=1 4=1 5=1 6=1728 9=1'
    if not lines[-1].endswith(old):
        sys.exit('変換結果の最後の層が想定と違います：' + lines[-1])
    lines[-1] = lines[-1].replace(old, new)
    lines.append('Crop                     crop_0                   1 1 full out0 -23309=2,36,36 -23310=2,-36,-36 -23311=2,1,2')
    with open(target, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    source, out = os.path.abspath(sys.argv[1]), os.path.join(os.path.abspath(sys.argv[2]), 'models-nose-animesharpv4')
    if sha256(source) != SOURCE:
        sys.exit('元のONNXのSHA-256が違います')
    pnnx = shutil.which('pnnx', path=os.path.dirname(sys.executable) + os.pathsep + os.environ['PATH'])
    if not pnnx:
        sys.exit('pnnxがありません')
    os.makedirs(out, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        widen(source, os.path.join(work, 'animesharpv4.onnx'))
        subprocess.run([pnnx, 'animesharpv4.onnx', 'inputshape=[1,3,64,64]', 'inputshape2=[1,3,96,80]'], cwd=work, check=True, stdout=subprocess.DEVNULL)
        adapt(os.path.join(work, 'animesharpv4.ncnn.param'), os.path.join(out, 'up2x-no-denoise.param'))
        shutil.copyfile(os.path.join(work, 'animesharpv4.ncnn.bin'), os.path.join(out, 'up2x-no-denoise.bin'))
    for name, expected in RESULT.items():
        actual = sha256(os.path.join(out, name))
        print(actual, name, '' if actual == expected else '※記録と違います（変換ツールの版の違いなど）')


main()
