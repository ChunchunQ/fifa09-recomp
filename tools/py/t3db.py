#!/usr/bin/env python3
"""t3db language databases (EA football 2006-2008, data/loc/*.db): read every text.
    python3 t3db.py file.db > out.tsv      id<TAB>text (\\n in a text = a new line)"""
import struct,sys
def load(d):
    assert d[:4]==b'DB\0\x08' and struct.unpack('>I',d[0x10:0x14])[0]==1
    n=struct.unpack('>H',d[0x34:0x36])[0]; sa=0x78+n*16; slen=struct.unpack('>I',d[0x30:0x34])[0]; t=d[sa:sa+slen]
    def dec(off,wide):
        ln=struct.unpack('>H',t[off:off+2])[0] if wide else t[off]; p=off+(2 if wide else 1); out=bytearray(); node=0; bit=0
        while len(out)<ln:
            b=(t[p+(bit>>3)]>>(7-(bit&7)))&1; bit+=1; i=t[4*node+b*2]
            if i==0: out.append(t[4*node+b*2+1]); node=0
            else: node=i
        return out.decode('utf-8','replace')
    r=[]
    for i in range(n):
        a,b=struct.unpack('>II',d[0x78+16*i:0x78+16*i+8]); r.append((dec(a,False),None if b==0xFFFFFFFF else dec(b,True)))
    return r
if __name__=='__main__':
    for k,v in load(open(sys.argv[1],'rb').read()):
        if v is not None: print(k+'\t'+v.replace('\r','').replace('\n','\\n'))
