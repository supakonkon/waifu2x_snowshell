# 画面写真に写す図を描く。使い方: python3 make.py <出力フォルダー>
import sys
from PIL import Image, ImageDraw

def scene(w, h, sky, seed, name):
    S = 4   # 大きく描いて縮める
    im = Image.new('RGB', (w * S, h * S)); d = ImageDraw.Draw(im)
    for y in range(h * S):
        t = y / (h * S); d.line([0, y, w * S, y], fill=tuple(int(a + (b - a) * t) for a, b in zip(*sky)))
    r, cx, cy = min(w, h) * S * .22, w * S * (.35 + .1 * seed % .4), h * S * .42
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(255, 236, 170), outline=(60, 50, 70), width=6)
    for k in range(3):
        x = w * S * (k * .36 - .05); p = [(x, h * S), (x + w * S * .22, h * S * (.55 + .06 * ((k + seed) % 3))), (x + w * S * .46, h * S)]
        d.polygon(p, fill=(90 + 30 * k, 130 + 15 * seed, 120 + 20 * k)); d.line(p, fill=(50, 50, 70), width=6, joint='curve')
    im.resize((w, h), Image.LANCZOS).save(f'{sys.argv[1]}/{name}.png')

A, B, C = ((250, 214, 190), (170, 190, 230)), ((180, 220, 240), (240, 240, 220)), ((225, 205, 240), (250, 225, 205))
for i, (w, h, sky, seed) in enumerate([(200, 300, A, 0), (250, 250, B, 1), (300, 200, C, 2), (200, 300, B, 3), (200, 300, C, 1), (250, 250, A, 2)]):
    scene(w, h, sky, seed, i + 1)
