"""Extract files from an Xbox 360 XGD2 disc image (XDVDFS).
  xiso_extract.py <iso> <out_dir> [path ...]   no paths = whole disc
Never commit what this writes."""
import os, struct, sys, time
T0 = time.time(); LIMIT = float(os.environ.get('XISO_LIMIT', '0'))
BASE = 0xFD90000
def walk(f, sector, size, path, out):
    f.seek(BASE + sector * 2048); data = f.read(size); seen = set()
    def node(off):
        if off * 4 >= len(data) or off in seen: return
        seen.add(off); o = off * 4
        l, r, sec, sz, attr, nl = struct.unpack_from('<HHIIBB', data, o)
        if l == 0xFFFF: return
        name = data[o + 14:o + 14 + nl].decode('latin1')
        if l: node(l)
        p = path + '/' + name
        if attr & 0x10:
            if sz: walk(f, sec, sz, p, out)
        else: out.append((p, sec, sz))
        if r: node(r)
    node(0)
iso, dst, want = sys.argv[1], sys.argv[2], set(sys.argv[3:])
with open(iso, 'rb') as f:
    f.seek(BASE + 0x10000)
    assert f.read(20) == b'MICROSOFT*XBOX*MEDIA', 'not an XGD2 image'
    rs, rz = struct.unpack('<II', f.read(8)); files = []; walk(f, rs, rz, '', files)
    for p, sec, sz in files:
        if want and p not in want: continue
        o = os.path.join(dst, *p.strip('/').split('/')); os.makedirs(os.path.dirname(o), exist_ok=True)
        if os.path.exists(o) and os.path.getsize(o) == sz: continue
        if LIMIT and time.time() - T0 > LIMIT: print('TIME LIMIT, run again', flush=True); break
        have = os.path.getsize(o) if os.path.exists(o) else 0
        if have > sz: have = 0
        f.seek(BASE + sec * 2048 + have); left = sz - have; stopped = False
        with open(o, 'ab' if have else 'wb') as w:
            while left:
                n = min(left, 1 << 24); w.write(f.read(n)); left -= n
                if LIMIT and left and time.time() - T0 > LIMIT: stopped = True; break
        if stopped: print('TIME LIMIT in', p, sz - left, '/', sz, 'run again', flush=True); break
        print(sz, p, flush=True)
