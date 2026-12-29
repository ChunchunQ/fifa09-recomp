import struct, sys
def find_base(f):
    for base in (0xFD90000, 0x2080000, 0x18300000, 0):
        f.seek(base + 0x10000)
        if f.read(20) == b'MICROSOFT*XBOX*MEDIA': return base
    raise SystemExit('no xdvdfs')
def walk(f, base, sector, size, path, out):
    f.seek(base + sector*2048); data = f.read(size)
    seen=set()
    def node(off):
        if off*4 >= len(data) or off in seen: return
        seen.add(off); o=off*4
        l,r,sec,sz,attr,nl = struct.unpack_from('<HHIIBB', data, o)
        if l==0xFFFF: return
        name = data[o+14:o+14+nl].decode('latin1')
        if l: node(l)
        p = path+'/'+name
        if attr & 0x10:
            if sz: walk(f, base, sec, sz, p, out)
        else: out.append((p, sec, sz))
        if r: node(r)
    node(0)
iso=sys.argv[1]
with open(iso,'rb') as f:
    base=find_base(f)
    f.seek(base+0x10000+20); rs,rz=struct.unpack('<II', f.read(8))
    out=[]; walk(f,base,rs,rz,'',out)
print('base', hex(base), 'files', len(out))
for p,s,z in sorted(out): print(f'{z:>12} {s:>9} {p}')
