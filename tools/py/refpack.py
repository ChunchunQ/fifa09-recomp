"""EA RefPack (10 FB) unpacking, and one file out of a BIG4 archive: big_get(path, name)."""
import struct
def ref(d):
    p=5; o=bytearray()
    while True:
        b=d[p]
        if b<0x80: c=d[p+1]; l=b&3; n=((b>>2)&7)+3; off=((b&0x60)<<3)+c+1; p+=2
        elif b<0xC0: c,e=d[p+1],d[p+2]; l=c>>6; n=(b&0x3f)+4; off=((c&0x3f)<<8)+e+1; p+=3
        elif b<0xE0: c,e,g=d[p+1:p+4]; l=b&3; n=((b&0xc)<<6)+g+5; off=((b&0x10)<<12)+(c<<8)+e+1; p+=4
        elif b<0xFC: l=((b&0x1f)<<2)+4; o+=d[p+1:p+1+l]; p+=1+l; continue
        else: l=b&3; o+=d[p+1:p+1+l]; return bytes(o)
        o+=d[p:p+l]; p+=l
        for _ in range(n): o.append(o[-off])
def big_list(path):
    f=open(path,'rb'); h=f.read(16); n,hd=struct.unpack('>II',h[8:]); f.seek(0); d=f.read(hd); p=16; F={}
    for i in range(n):
        o,s=struct.unpack('>II',d[p:p+8]); e=d.index(b'\0',p+8); F[d[p+8:e].decode('latin1')]=(o,s); p=e+1
    return F
def big_get(path,name):
    o,s=big_list(path)[name]; f=open(path,'rb'); f.seek(o); x=f.read(s); return ref(x) if x[:2]==b'\x10\xfb' else x
