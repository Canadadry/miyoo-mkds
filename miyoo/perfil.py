# perfil.py symboles.txt(llvm-nm -n) echantillons.bin : temps par fil et par fonction
import struct,sys,bisect,collections
sym=[]
for l in open(sys.argv[1]):
    q=l.split()
    if len(q)==3 and q[1] in 'tT' and not q[2].startswith('$'): sym.append((int(q[0],16)&~1,q[2]))
sym.sort(); ad=[a for a,_ in sym]
b=open(sys.argv[2],'rb').read(); base,n=struct.unpack('<2I',b[:8]); hil=collections.Counter(); fn=collections.defaultdict(collections.Counter)
def nom(p):
    p-=base
    if not 0<=p<ad[-1]+100000: return None
    return sym[bisect.bisect_right(ad,p)-1][1]
import re
for i in range(n):
    pc,lr,t=struct.unpack_from('<3I',b,8+12*i); x=nom(pc)
    if x is None: x='[lib] <- '+(nom(lr) or '?')
    hil[t]+=1; fn[t][x]+=1
print(n,'échantillons')
for t,c in hil.most_common(9):
    jeu=sum(v for k,v in fn[t].items() if re.match(r'(f|t|a|o\d_)?_?[0-9A-Fa-f_]{7,}|fn_|func',k))
    print(f'-- fil {t}: {c*100/n:.1f}%  (code du jeu {jeu*100/n:.1f}%)'); print('   ',', '.join(f'{k} {v*100/n:.1f}' for k,v in fn[t].most_common(int(sys.argv[3]) if len(sys.argv)>3 else 16)))
