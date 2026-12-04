import sys, numpy as np
sys.path.insert(0,"/home/user/fnvisometric/tools/portraits")
import make_portrait as mp
from PIL import Image
tr={int(r[0]):(int(r[1]),int(r[2])) for r in np.load("track.npy")}
def aligned(i):
    a=np.asarray(Image.open("frames/f%03d.png"%i).convert("RGB")).astype(np.float32)
    dy,dx=tr[i]
    return np.roll(a,(-dy,-dx),(0,1))
H,W=704,1248
yy,xx=np.mgrid[0:H,0:W].astype(np.float32)
def ell(cx,cy,rx,ry,soft=0.25):
    d=((xx-cx)/rx)**2+((yy-cy)/ry)**2
    return np.clip((1-d)/soft,0,1)[...,None]
base=aligned(2)
mouthmask=ell(620,395,95,70)
eyemask=np.maximum(ell(551,250,48,30),ell(683,243,48,30))
picks=[2,37,25,21,107,47]
frames=[base*(1-mouthmask)+aligned(i)*mouthmask for i in picks]  # decontaminated below
blink=base*(1-eyemask)+aligned(17)*eyemask
# key the checkerboard background from the base frame
rgb=base
chroma=rgb.max(-1)-rgb.min(-1)
bg=(chroma<16)&(rgb.min(-1)>180)
h,w=bg.shape; seen=np.zeros_like(bg)
st=[(y,x) for x in range(w) for y in (0,h-1) if bg[y,x]]+[(y,x) for y in range(h) for x in (0,w-1) if bg[y,x]]
for p in st: seen[p]=True
while st:
    y,x=st.pop()
    for ny,nx in ((y-1,x),(y+1,x),(y,x-1),(y,x+1)):
        if 0<=ny<h and 0<=nx<w and not seen[ny,nx] and bg[ny,nx]:
            seen[ny,nx]=True; st.append((ny,nx))
face=(((xx-620)/112)**2+((yy-310)/165)**2)<1
loose=(chroma<34)&(rgb.min(-1)>140)&(yy<470)&~face
alpha=np.where(seen|(bg&~face)|loose,0.0,1.0)
# 1px erode + soften to lose the checker fringe
er=alpha.copy()
for d in ((1,0),(-1,0),(0,1),(0,-1)): er=np.minimum(er,np.roll(alpha,d,(0,1)))
soft=er.copy()
for d in ((1,0),(-1,0),(0,1),(0,-1)): soft+=np.roll(er,d,(0,1))
alpha=np.clip(soft/5,0,1)
# second erode pass, then decontaminate: edge pixels take the colour of the opaque
# interior next to them (kills the light checker halo around hair strands)
er2=alpha.copy()
for d in ((1,0),(-1,0),(0,1),(0,-1)): er2=np.minimum(er2,np.roll(alpha,d,(0,1)))
alpha=np.maximum(er2, alpha*0.5)
solid=(er2>0.99).astype(np.float32)
acc=np.zeros(base.shape,np.float32); wsum=np.zeros(base.shape[:2],np.float32)
for dy in range(-4,5):
    for dx in range(-4,5):
        acc+=np.roll(base*solid[...,None],(dy,dx),(0,1)); wsum+=np.roll(solid,(dy,dx),(0,1))
interior=acc/np.maximum(wsum,1e-3)[...,None]
fringe=((alpha>0.02)&(er2<0.99)&(wsum>0))[...,None]
def decon(img): return np.where(fringe, interior*0.85, img)
alpha=alpha*255
ys,xs=np.nonzero(alpha>8); l,t,r,b=xs.min(),ys.min(),xs.max()+1,ys.max()+1
print("bounds",l,t,r,b)
Wd=720; sc=Wd/(r-l); size=(Wd,int(round((b-t)*sc)))
def fin(im,a):
    rgba=np.concatenate([im,a[...,None]],-1)
    pil=Image.fromarray(np.clip(rgba,0,255).astype(np.uint8),"RGBA").crop((l,t,r,b)).resize(size,Image.LANCZOS)
    return np.asarray(pil).astype(np.float32)
import os
od="out/Sunny_Smiles"; os.makedirs(od,exist_ok=True)
names=["rest","slight","open","aah","ee","oo"]
for k,f in enumerate(frames):
    o=fin(decon(f),alpha); mp.write_dds(f"{od}/mouth{k}.dds",o)
    Image.fromarray(o.astype(np.uint8),"RGBA").save(f"out/prev_{k}_{names[k]}.png")
eb=fin(blink,alpha*eyemask[...,0]); mp.write_dds(f"{od}/eyes.dds",eb)
Image.fromarray(eb.astype(np.uint8),"RGBA").save("out/prev_eyes.png")
open(f"{od}/portrait.txt","w").write(f"size {size[0]} {size[1]}\n# frames: mouth0 rest/closed, 1 slightly open, 2 open, 3 wide open, 4 wide (ee), 5 round (oo); eyes = blink layer\n")
# preview sheet over a dark background
sheet=Image.new("RGB",(size[0]*4//2,size[1]*2//2),(40,34,30))
ims=[Image.open(f"out/prev_{k}_{names[k]}.png") for k in range(6)]
eyes=Image.open("out/prev_eyes.png"); b0=ims[0].copy(); b0.alpha_composite(eyes); ims.append(b0)
sheet=Image.new("RGB",(size[0]//2*4,size[1]//2*2),(40,34,30))
for k,im in enumerate(ims):
    im=im.resize((size[0]//2,size[1]//2)); sheet.paste(im,((k%4)*size[0]//2,(k//4)*size[1]//2),im)
sheet.save("out/sheet.png"); print(size)
