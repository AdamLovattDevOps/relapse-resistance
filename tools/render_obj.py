import sys, math
from PIL import Image, ImageDraw
def load(p):
    V,F=[],[]
    for l in open(p):
        if l.startswith('v '): V.append([float(x) for x in l.split()[1:4]])
        elif l.startswith('f '): F.append([int(t.split('/')[0])-1 for t in l.split()[1:4]])
    return V,F
def render(p,out,size=420,axis=(0,1)):
    V,F=load(p)
    if not V: return
    xs=[v[axis[0]] for v in V]; ys=[v[axis[1]] for v in V]; zs=[v[2] for v in V]
    mnx,mxx,mny,mxy=min(xs),max(xs),min(ys),max(ys)
    s=(size-40)/max(mxx-mnx,mxy-mny,1e-6)
    img=Image.new('RGB',(size,size),(18,18,20)); dr=ImageDraw.Draw(img)
    def proj(v): return (20+(v[axis[0]]-mnx)*s, size-20-(v[axis[1]]-mny)*s)
    tris=sorted(F,key=lambda f: -sum(V[i][2] for i in f if i<len(V))/3)
    for f in tris:
        if max(f)>=len(V): continue
        a,b,c=[V[i] for i in f]
        u=[b[i]-a[i] for i in range(3)]; w=[c[i]-a[i] for i in range(3)]
        n=[u[1]*w[2]-u[2]*w[1], u[2]*w[0]-u[0]*w[2], u[0]*w[1]-u[1]*w[0]]
        L=math.sqrt(sum(x*x for x in n)) or 1
        sh=abs(n[2]/L)*0.75+0.25
        col=(int(230*sh),int(70*sh),int(70*sh))
        dr.polygon([proj(a),proj(b),proj(c)],fill=col,outline=(35,35,38))
    img.save(out)
for name in sys.argv[1:]:
    render(f"meshes/{name}.obj", f"/tmp/render_{name}.png")
    print("rendered",name)
