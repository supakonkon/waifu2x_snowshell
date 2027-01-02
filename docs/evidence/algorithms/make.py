# 試験画像: 同じ観点(階段、ノイズ、薄い線、平らな面)を1枚に並べる
from PIL import Image,ImageDraw,ImageFont; import numpy as np, io, sys
import math
W,H=320,240
im=Image.new('RGB',(W,H),(244,226,210)); d=ImageDraw.Draw(im)
# 左上: 階段(アンチエイリアスなしの斜線と円)
d.rectangle([0,0,159,119],fill=(236,240,246))
for x0,y0,x1,y1,w in [(8,100,70,8,1),(20,108,150,60,1),(8,20,150,34,2),(90,110,120,6,3)]: d.line([x0,y0,x1,y1],fill=(40,36,60),width=w)
d.ellipse([84,40,140,96],outline=(40,36,60),width=2,fill=(246,170,160))
# 右上: 薄い線(面との差が小さい1px線。アンチエイリアスあり)
S=8; t=Image.new('RGB',(160*S,120*S),(250,224,208)); e=ImageDraw.Draw(t)
for i,dc in enumerate([6,10,16,24,36,50]):
    y=(10+i*18)*S; c=(250-dc,224-dc,208-dc); e.line([8*S,y,100*S,y+8*S],fill=c,width=S); e.arc([(104)*S,y-6*S,(152)*S,y+14*S],200,340,fill=c,width=S)
im.paste(t.resize((160,120),Image.LANCZOS),(160,0))
# 左下: 強いノイズ(同じ絵+雑音) 
rng=np.random.default_rng(1)
a=np.zeros((120,160,3))+np.array([150,185,225]); y,x=np.mgrid[0:120,0:160]
a-= (y/120*50)[...,None]; q=Image.fromarray(a.astype('uint8')); g=ImageDraw.Draw(q); g.ellipse([20,30,80,90],fill=(250,225,205),outline=(50,40,60),width=2); g.line([90,20,150,100],fill=(50,40,60),width=2); g.line([90,60,150,70],fill=(120,140,180),width=1)
a=np.asarray(q).astype(float)+rng.normal(0,14,(120,160,3)); im.paste(Image.fromarray(a.clip(0,255).astype('uint8')),(0,120))
# 右下: 平らな面(単色とゆるいグラデーション)と弱いJPEGノイズ
f=np.zeros((120,160,3)); f[:60]=[226,206,236]; f[60:]=np.array([190,214,240])-(x[60:]/160*24)[...,None]
im.paste(Image.fromarray(f.astype('uint8')),(160,120)); ImageDraw.Draw(im).ellipse([210,150,270,210],fill=(255,240,220),outline=(60,50,70),width=2)
im.save('test.png')
b=io.BytesIO(); im.save(b,'JPEG',quality=40); Image.open(b).save('testjpg.png')
