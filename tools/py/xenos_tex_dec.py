import struct,sys,numpy as np
from PIL import Image
def tiled_offset(x, y, width, log_bpp):
    aligned_width = (width + 31) & ~31
    macro = ((x >> 5) + (y >> 5) * (aligned_width >> 5)) << (log_bpp + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << log_bpp
    offset = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4)
    return ((((offset & ~511) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> log_bpp)
def textures(d):
    m=struct.unpack('>I',d[8:12])[0]; p=16; r=[]
    for j in range(m):
        oo,ss=struct.unpack_from('>II',d,p); ee=d.index(b'\0',p+8); r.append((d[p+8:ee].decode(),oo,ss)); p=ee+1
    return r
def d565(v): return np.array([((v>>11)&31)*255//31,((v>>5)&63)*255//63,(v&31)*255//31])
def decode(t):
    w0,w1=struct.unpack('>II',t[0x180:0x188]); fmt=w0&63
    W=(w1&0x1fff)+1; H=((w1>>13)&0x1fff)+1
    data=t[0x1000:]
    bw,bh=(W+3)//4,(H+3)//4; pw=(bw+31)&~31
    img=np.zeros((bh*4,bw*4,4),np.uint8)
    for by in range(bh):
        for bx in range(bw):
            o=tiled_offset(bx,by,bw,4)*16
            b=data[o:o+16]; b=bytes(v for i in range(0,16,2) for v in (b[i+1],b[i]))
            a0,a1=b[0],b[1]; ab=int.from_bytes(b[2:8],'little')
            pal=[a0,a1]+([((6-i)*a0+(i+1)*a1)//7 for i in range(6)] if a0>a1 else [((4-i)*a0+(i+1)*a1)//5 for i in range(4)]+[0,255])
            c0,c1=struct.unpack('<HH',b[8:12]); cb=int.from_bytes(b[12:16],'little')
            p0,p1=d565(c0),d565(c1); cp=[p0,p1,(2*p0+p1)//3,(p0+2*p1)//3]
            for i in range(16):
                img[by*4+i//4,bx*4+i%4,:3]=cp[(cb>>(2*i))&3]; img[by*4+i//4,bx*4+i%4,3]=pal[(ab>>(3*i))&7]
    return fmt,W,H,img[:H,:W]
if __name__=='__main__':
    for f in sys.argv[1:]:
        d=open(f,'rb').read()
        for nm,oo,ss in textures(d):
            t=d[oo:oo+ss]
            if len(t)>0x1000 and t[0x180:0x184]!=b'\0'*4:
                try:
                    fmt,W,H,img=decode(t); print(f,nm,fmt,W,H)
                    Image.fromarray(img).save(f.split('/')[-1]+'_'+nm+'.png')
                except Exception as e: print(f,nm,'err',e)
