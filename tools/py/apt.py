"""apt.py: EA Apt screens (data/ui/*.big): consts(big, name) and dis(...): the ActionScript, readable. Usage: apt.py find REGEX | apt.py dis DATAk NAME [grep]"""
import sys,struct,re,os; sys.path.insert(0,os.path.dirname(__file__))
from refpack import big_get,big_list
def sub(b):
    n=struct.unpack('>I',b[8:12])[0]; p=16; F={}
    for i in range(n):
        o,s=struct.unpack('>II',b[p:p+8]); e=b.index(b'\0',p+8); F[b[p+8:e].decode('latin1')]=b[o:o+s]; p=e+1
    return F
def items(c):
    n=struct.unpack('>I',c[0x18:0x1c])[0]; R=[]
    for i in range(min(n,(len(c)-0x20)//8)):
        t,v=struct.unpack('>II',c[0x20+8*i:0x28+8*i])
        e=c.find(b'\0',v) if t==1 else 0; R.append((t,c[v:e if e>=0 else len(c)].decode('latin1') if t==1 else v))
    return R
N={0x14:"strlen",0x15:"substr",0x20:"settarget2",0x22:"getprop",0x23:"setprop",0x24:"clonesprite",0x25:"removesprite",0x27:"startdrag",0x28:"stopdrag",0x29:"strcmp",0x2a:"throw",0x2b:"cast",0x2c:"implements",0x30:"random",0x31:"mblen",0x32:"ord",0x33:"chr",0x35:"mbsubstr",0x45:"targetpath",0x46:"enum",0:"end",4:"nextframe",0x9a:"geturl2",5:'prevframe',6:'play',7:'stop',0xa:'add',0xb:'sub',0xc:'mul',0xd:'div',0xe:'eq',0xf:'lt',0x10:'and',0x11:'or',0x12:'not',0x13:'streq',0x17:'pop',0x18:'int',0x1c:'getvar',0x1d:'setvar',0x21:'concat',0x26:'trace',0x34:'gettime',0x3a:'delete',0x3b:'delete2',0x3c:'deflocal',0x3d:'callfunc',0x3e:'return',0x3f:'mod',0x40:'new',0x41:'var',0x42:'array',0x43:'object',0x44:'typeof',0x47:'add2',0x48:'lt2',0x49:'eq2',0x4a:'num',0x4b:'str',0x4c:'dup',0x4d:'swap',0x4e:'getmember',0x4f:'setmember',0x50:'inc',0x51:'dec',0x52:'callmethod',0x53:'newmethod',0x54:'instanceof',0x55:'enum2',0x56:'THIS',0x58:'_global',0x59:'0',0x5a:'1',0x5b:'callfunc_pop',0x5c:'callfunc_setvar',0x5d:'callmethod_pop',0x5e:'callmethod_setvar',0x60:'bitand',0x61:'bitor',0x62:'bitxor',0x63:'shl',0x64:'shr',0x65:'ushr',0x66:'stricteq',0x67:'gt',0x69:'extends',0x70:'this',0x71:'_global',0x72:'zero_setvar',0x73:'true',0x74:'false',0x75:'null',0x76:'undefined'}
S1={0xa2:'const',0xae:'getvar',0xaf:'.member',0xb0:'callfunc_pop',0xb1:'callfunc',0xb2:'callmethod_pop',0xb3:'callmethod'}
def dis(a,I,out=print):
    U=lambda o:struct.unpack('>I',a[o:o+4])[0]
    cs=lambda o:a[o:a.index(b'\0',o)].decode('latin1') if o<len(a) else '?'
    def val(i,pool):
        t,v=I[i]
        return repr(v) if t==1 else 'r%d'%v if t==4 else repr(bool(v)) if t==5 else 'f%s'%struct.unpack('>f',struct.pack('>I',v))[0] if t==6 else str(v if v<1<<31 else v-(1<<32)) if t==7 else (repr(I[pool[v]][1]) if v<len(pool) else 'L%d'%v) if t==8 else 'undef'
    done=0; p=0
    while p<len(a)-12:
        # a constant pool instruction starts each script
        if a[p]!=0x88: p+=1; continue
        q=(p+4)&~3 if (p+1)%4 else p+1; n,ptr=U(q),U(q+4)
        if not(0<n<20000 and ptr+4*n<=len(a) and ptr%4==0): p+=1; continue
        pool=[U(ptr+4*k) for k in range(n)]
        if any(x>=len(I) for x in pool): p+=1; continue
        out('=== script %X pool %d'%(p,n)); p=q+8; ends=[]; labels={}
        for _ in range(400000):
            if p>=len(a): break
            o=a[p]; at=p; p+=1; al=lambda x:(x+3)&~3
            while ends and at>=ends[-1]: ends.pop(); out('  '*len(ends)+'}')
            ind='  '*len(ends)+'%05X '%at; s=lambda i: repr(I[pool[i]][1]) if i<len(pool) else 'L%d'%i
            if o in S1: out(ind+S1[o]+' '+s(a[p])); p+=1
            elif o==0xa3: out(ind+'const '+s(a[p]*256+a[p+1])); p+=2
            elif o==0xa1 or 0xa4<=o<=0xa7: q=al(p); out(ind+{0xa1:'str',0xa4:'getvar',0xa5:'.member',0xa6:'setvar',0xa7:'setmember'}[o]+' '+repr(cs(U(q)))); p=q+4
            elif o==0xb5: out(ind+'%d'%a[p]); p+=1
            elif o==0xb6: out(ind+'%d'%(a[p]*256+a[p+1])); p+=2
            elif o in(0xb7,0xb4): out(ind+'num %d'%U(p)); p+=4
            elif o==0xb9: out(ind+'r%d'%a[p]); p+=1
            elif o==0x96: q=al(p); n,ptr=U(q),U(q+4); out(ind+'push '+', '.join(val(U(ptr+4*k),pool) for k in range(n))); p=q+8
            elif o in(0x99,0x9d,0xb8): q=al(p); d=struct.unpack('>i',a[q:q+4])[0]; p=q+4; out(ind+{0x99:'jump',0x9d:'if_true',0xb8:'if_false'}[o]+' -> %05X'%(p+d))
            elif o==0x87: q=al(p); out(ind+'setreg r%d'%U(q)); p=q+4
            elif o==0x8e: q=al(p); nm,np,fl,pp,sz=struct.unpack('>5I',a[q:q+20]); p=q+28; pr=[(U(pp+8*k),cs(U(pp+8*k+4))) for k in range(np)] if np<20 else []; out(ind+'function2 %s(%s) flags %06X {'%(cs(nm),', '.join('%s=r%d'%(x[1],x[0]) for x in pr),fl)); ends.append(p+sz)
            elif o==0x9b: q=al(p); nm,np,pp,sz=struct.unpack('>4I',a[q:q+16]); p=q+24; out(ind+'function %s(%s) {'%(cs(nm),', '.join(cs(U(pp+4*k)) for k in range(np)) if np<20 else '')); ends.append(p+sz)
            elif o==0x88: q=al(p); n,ptr=U(q),U(q+4); pool=[U(ptr+4*k) for k in range(n)]; out(ind+'pool %d'%n); p=q+8
            elif o in(0x81,0x8b,0x8c,0x9f,0x83): q=al(p); out(ind+'op%02X %X'%(o,U(q))); p=q+4+(4 if o==0x83 else 0)
            elif o==0:
                out(ind+'end'); 
                if not ends: break
            elif o in N: out(ind+N[o])
            else: out(ind+'?? %02X'%o); break
        done+=1
    return done
def main():
    if sys.argv[1]=='find':
        for k in range(7):
            for nm in big_list(f'Game/data{k}.big'):
                if nm.startswith('data/ui') and nm.endswith('.big'):
                    b=big_get(f'Game/data{k}.big',nm)
                    if b[:3]!=b'BIG': continue
                    for x,c in sub(b).items():
                        if c[:4]==b'Apt ' :
                            h=[v for t,v in items(c) if t==1 and re.search(sys.argv[2],v)]
                            if h: print(k,nm,h[:8])
    else:
        F=sub(big_get(f'Game/data{sys.argv[2]}.big',sys.argv[3])); dis(F['0'],items(F['1']))
if __name__=='__main__': main()
