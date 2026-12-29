"""uiart.py <regex> <out dir>: the menu pictures (data/ui/artassets/**.big, RenderWare 4 textures) as PNG. Game data: out dir never in git."""
import sys,os,re,struct,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from PIL import Image
from apt import sub
from refpack import big_list,ref
def off(x,y,w,lb):
    aw=(w+31)&~31; M=((x>>5)+(y>>5)*(aw>>5))<<(lb+7); u=((x&7)+((y&6)<<2))<<lb
    o=M+((u&~15)<<1)+(u&15)+((y&8)<<(3+lb))+((y&1)<<4)
    return (((o&~511)<<3)+((o&448)<<2)+(o&63)+((y&16)<<7)+(((((y&8)>>2)+(x>>3))&3)<<6))>>lb
def c565(v): return np.stack([((v>>11)&31)*255//31,((v>>5)&63)*255//63,(v&31)*255//31],-1).astype(np.int32)
def decode(b):
    base=struct.unpack('>I',b[0x44:0x48])[0]; w0,w1=struct.unpack('>II',b[0x180:0x188]); f=w0&63; W=(w1&0x1fff)+1; H=((w1>>13)&0x1fff)+1
    data=b[base:]
    if f==6:
        x,y=np.meshgrid(np.arange(W),np.arange(H)); o=off(x,y,W,2); a=np.frombuffer(data[:len(data)//4*4],np.uint8).reshape(-1,4)
        o=np.minimum(o,len(a)-1); p=a[o]; return Image.fromarray(np.stack([p[...,1],p[...,2],p[...,3],p[...,0]],-1))
    if f in (18,19,20):
        bs=8 if f==18 else 16; bw,bh=(W+3)//4,(H+3)//4; x,y=np.meshgrid(np.arange(bw),np.arange(bh)); o=off(x,y,bw,3 if bs==8 else 4)
        a=np.frombuffer(data[:len(data)//bs*bs],'>u2').reshape(-1,bs//2).astype(np.int64); q=a[np.minimum(o,len(a)-1)]
        c=q[...,-4:]; p0,p1=c565(c[...,0]),c565(c[...,1]); bits=c[...,2]|(c[...,3]<<16)
        pal=np.stack([p0,p1,(2*p0+p1)//3,(p0+2*p1)//3],-2); three=(c[...,0]<=c[...,1]) if f==18 else np.zeros(bits.shape,bool)
        pal[three,2]=((p0+p1)//2)[three]; pal[three,3]=0
        out=np.zeros((bh*4,bw*4,4),np.uint8); out[...,3]=255
        if f==20:
            A0,A1=q[...,0]&255,q[...,0]>>8; ab=q[...,1]|(q[...,2]<<16)|(q[...,3]<<32)
            P=[A0,A1]+[np.where(A0>A1,((6-i)*A0+(i+1)*A1)//7,(((4-i)*A0+(i+1)*A1)//5 if i<4 else (0 if i==4 else 255))) for i in range(6)]; P=np.stack(P,-1)
        for i in range(16):
            k=(bits>>(2*i))&3; out[i//4::4,i%4::4,:3]=np.take_along_axis(pal,k[...,None,None],-2)[...,0,:]
            if f==18: out[i//4::4,i%4::4,3]=np.where(three&(k==3),0,255)
            if f==19: out[i//4::4,i%4::4,3]=((q[...,i//4]>>(4*(i%4)))&15)*17
            if f==20: out[i//4::4,i%4::4,3]=np.take_along_axis(P,((ab>>(3*i))&7)[...,None],-1)[...,0]
        return Image.fromarray(out[:H,:W])
    raise ValueError('format %d'%f)
if __name__=='__main__':
    rx=re.compile(sys.argv[1]); os.makedirs(sys.argv[2],exist_ok=True); n=0
    for k in (0,5,6):
        path=f'Game/data{k}.big'; fh=open(path,'rb')
        for nm,(o,s) in big_list(path).items():
            if not rx.search(nm) or not nm.endswith('.big'): continue
            fh.seek(o); x=fh.read(s); x=ref(x) if x[:2]==b'\x10\xfb' else x
            try:
                for t,b in sub(x).items():
                    if b[:4]==b'\x89RW4':
                        im=decode(b); im.save(os.path.join(sys.argv[2],nm.split('artassets/')[-1].replace('/','_')[:-4]+'.png')); n+=1
            except Exception as e: print(nm,e)
    print(n,'pictures')
