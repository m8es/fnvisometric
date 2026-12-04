# Lines every frame of a talking-head clip up on frame 1 (scale, rotation, shift), matching the
# upper face. Usage: python align_frames.py <work>   (expects <work>/frames/fNNN.png)
import numpy as np, math, os, sys, glob
from PIL import Image
W_=sys.argv[1] if len(sys.argv)>1 else '.'
N=len(glob.glob(os.path.join(W_,'frames','f*.png')))
def load(i): return Image.open(os.path.join(W_,'frames','f%03d.png'%i)).convert('RGB')
C=(470.0,380.0)
def warp(im,p,res=Image.BILINEAR):
    s,a,tx,ty=p; ca,sa=math.cos(a)*s,math.sin(a)*s; cx,cy=C
    # input = M*(out-c)+c+t
    A=(ca,-sa,cx+tx-ca*cx+sa*cy, sa,ca,cy+ty-sa*cx-ca*cy)
    return im.transform(im.size,Image.AFFINE,A,resample=res)
def feat(im,f):
    g=np.asarray(im.convert('L').resize((928//f,928//f),Image.BILINEAR)).astype(np.float32)
    gx=np.roll(g,-1,1)-g; gy=np.roll(g,-1,0)-g
    return np.stack([g*0.3,gx,gy],-1)
base=load(1)
def region(f): return (slice(180//f,450//f),slice(310//f,630//f))
def cost(im,p,bf,f):
    w=feat(warp(im,p),f); r=region(f)
    return np.abs(w[r]-bf[r]).mean()
out=[]
p=[1.0,0.0,0.0,0.0]
for i in range(1,N+1):
    im=load(i)
    for f,steps in ((4,[0.03,0.03,8,8]),(2,[0.01,0.01,2,2]),(1,[0.004,0.004,1,1])):
        bf=feat(base,f); step=list(steps); c=cost(im,p,bf,f)
        for it in range(30):
            imp=False
            for k in range(4):
                for sgn in (1,-1):
                    q=list(p); q[k]+=sgn*step[k]; cq=cost(im,q,bf,f)
                    if cq<c: p,c,imp=q,cq,True
            if not imp:
                step=[x/2 for x in step]
                if step[2]<steps[2]/4: break
    out.append([i]+p+[c])
    if i%10==1: print(i,['%.3f'%x for x in p],'%.2f'%c,flush=True)
np.save(os.path.join(W_,'align.npy'),np.array(out))
os.makedirs(os.path.join(W_,'al'),exist_ok=True)
for r in out: warp(load(int(r[0])),r[1:5]).save(os.path.join(W_,'al','a%03d.png'%int(r[0])))
