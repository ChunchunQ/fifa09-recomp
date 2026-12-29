# FIFA 09: regpu/src/fifa09_button_table.h from the player's own files: where the letters are in every button picture (boxes and hashes
# only, no picture data). Input: a pickle {(name, part): (size, format, pitch, bytes, hash, RGBA array)} of data0.big's
# data/ui/external/ion_sports07/platform/proxy/art/*.big (data1.big's platform/xenon/art are the same pictures).
#   python3 tools/py/make_button_table.py <icons.pkl>
import pickle,sys,os,numpy as np
P={k[0]:v for k,v in pickle.load(open(sys.argv[1],'rb')).items()}
K={'LS':('ls','L','Stick'),'RS':('rs','R','Stick'),'L3':('lstick_press','L3','Text'),'R3':('rstick_press','R3','Text'),'LB':('left_shoulder','L1','Text'),'RB':('right_shoulder','R1','Text'),
 'LT':('left_trigger','L2','Text'),'RT':('right_trigger','R2','Text'),'A':('a','cross','Disc'),'B':('b','circle','Disc'),'X':('x','square','Disc'),'Y':('y','triangle','Disc'),'S':('start','options','Face'),'K':('back','share','Face'),'G':('guide','house','Guide')}
S={'a':'A','b':'B','x':'X','y':'Y','start':'S','select':'K','lb':'LB','rb':'RB','lt':'LT','rt':'RT','l3':'L3','r3':'R3','hud':'G','las':'L3','ras':'R3'}
for s,k in(('las','LS'),('ras','RS')):
  for v in 'u ud r none lr l d all'.split(): S[f'{s}_{v}']=k
out=[];pics=[]
for n in list(S)+['lbrb','ltrt']:
  (w,h),_,_,_,hh,t=P[n]; t=t.astype(int); L=t[...,:3].mean(-1); first=len(out)
  if n=='lbrb': cells=[(0,0,20,h,'LB'),(20,0,40,h,'RB'),(40,0,60,h,'LB'),(60,0,80,h,'RB')]
  elif n=='ltrt': cells=[(0,0,28,26,'LT'),(28,0,56,26,'LT'),(0,26,28,52,'RT'),(28,26,56,52,'RT')]
  elif S[n] in 'ABXY': cells=[(0,0,w,h,S[n])]
  else: cells=[(0,0,w//2-(5 if S[n] in ('LS','RS') else 0),h,S[n]),(w//2,0,w,h,S[n])]
  for x0,y0,x1,y1,k in cells:
    a=t[y0:y1,x0:x1,3]; l=L[y0:y1,x0:x1]; op=a>200
    if K[k][2]=='Disc':
      ys,xs=np.nonzero(a>128); b=(xs.min(),ys.min(),xs.max()+1,ys.max()+1); dk=True; tr=False
    else:
      dk=np.median(l[op])<128
      if k=='G': ys,xs=np.nonzero(a>128); cx,cy=(xs.min()+xs.max()+1)/2+x0,(ys.min()+ys.max()+1)/2+y0; b=(int(cx-9),int(cy-9),int(cx+9),int(cy+9)); tr=False
      else:
        m=op&((l>150) if dk else (l<110)); c=np.nonzero(m.sum(0)>1)[0]; r=np.nonzero(m.sum(1)>1)[0]
        b=(x0+c.min(),y0+r.min(),x0+c.max()+1,y0+r.max()+1); tr=k in 'SK' or (b[3]-b[1])>(b[2]-b[0])
    print(n,k,'dark' if dk else 'light',tuple(int(v) for v in b),tr)
    q=K[k]; out.append(f'    {{ "{q[0]}", "{q[1]}", {", ".join(str(int(v)) for v in b)}, {str(bool(dk)).lower()}, {q[2]}, {str(bool(tr)).lower()} }},')
  pics.append((n,w,h,hh,first))
# the big pictures of the console's pad (controllerimage/controller_xbox360.big, 8c_controllersetup.big): the logo becomes a plain button
for n,w,h,hh,b in(('pad',436,248,0x860739C8F0FFA860,(190,128,244,167)),('pad, turned',340,328,0xF5A42352E3F9C5A0,(95,141,125,184))):
  pics.append((n,w,h,hh,len(out))); out.append(f'    {{ "guide", "", {b[0]}, {b[1]}, {b[2]}, {b[3]}, false, Plain, false }},')
o='// Made by tools/py/make_button_table.py: the boxes of the letters in FIFA 09\'s button pictures. No picture data.\n#pragma once\nenum Shape : uint8_t { Face, Text, Stick, Guide, Disc, Plain };   // Disc: a coloured round button (A B X Y), its box is the whole disc; Plain: an oval button without a sign\nstruct Item { const char* key; const char* ps; int16_t x0, y0, x1, y1; bool dark; Shape shape; bool turned; };   // turned: x and y swapped\nconstexpr Item kItems[] = {\n'+'\n'.join(out)+'\n};\nstruct Picture { uint16_t width, height; uint64_t hash; uint16_t first, count; };\nconstexpr Picture kPictures[] = {\n'
for i,(n,w,h,hh,f) in enumerate(pics):
  e=pics[i+1][4] if i+1<len(pics) else len(out); o+=f'    {{ {w}, {h}, 0x{hh:016X}ull, {f}, {e-f} }},   // {n}\n'
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../regpu/src/fifa09_button_table.h'),'w').write(o+'};\n')
