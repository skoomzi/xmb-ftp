# Checks a PSP ELF's import table: every stub slot must belong to exactly one library entry.
# Usage: python test/stubcheck.py pspftp.elf   (0.1.2's broken table showed sceNetInit claimed twice)
import struct,sys
d=open(sys.argv[1],'rb').read()
shoff,=struct.unpack_from('<I',d,0x20); shentsize,shnum,shstrndx=struct.unpack_from('<HHH',d,0x2e)
secs=[struct.unpack_from('<IIIIIIIIII',d,shoff+i*shentsize) for i in range(shnum)]
stroff=secs[shstrndx][4]
names={d[stroff+s[0]:d.index(b'\0',stroff+s[0])].decode():s for s in secs}
def v2o(v):
    for s in secs:
        if s[1]==1 and s[3]<=v<s[3]+s[5]: return v-s[3]+s[4]
def cstr(v):
    o=v2o(v); return d[o:d.index(b'\0',o)].decode()
txt=names['.sceStub.text']; slots={a:[] for a in range(txt[3],txt[3]+txt[5],8)}
st=names['.lib.stub']; bad=0
for o in range(st[4],st[4]+st[5],20):
    np,ver,attr,el,vc,fc,nidp,stp=struct.unpack_from('<IHHBBHII',d,o)
    for i in range(fc):
        a=stp+8*i
        if a not in slots: print('  entry %s slot %08X outside stub text'%(cstr(np),a)); bad+=1
        else: slots[a].append(cstr(np))
for a,l in slots.items():
    if len(l)!=1: print('  slot %08X claimed by %s'%(a,l or 'nobody')); bad+=1
print(sys.argv[1].split('/')[-1], 'OK' if not bad else '%d PROBLEMS'%bad)
