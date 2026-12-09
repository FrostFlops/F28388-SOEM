#!/usr/bin/env python3
"""ELF load-section digest / compare for the TI .out images.
usage: python elfload.py sum FILE...      -> sha256[:16] of all SHF_ALLOC sections, of PT_LOAD segments
       python elfload.py cmp A.out B.out  -> SECT/PHDR SAME|DIFF (CM .out files are not byte-reproducible)"""
import struct, sys, hashlib
def sections(path):
    d = open(path,'rb').read()
    assert d[:4] == b'\x7fELF' and d[4] == 1
    en = '<' if d[5]==1 else '>'
    (e_type,e_machine,e_version,e_entry,e_phoff,e_shoff,e_flags,e_ehsize,e_phentsize,e_phnum,e_shentsize,e_shnum,e_shstrndx) = struct.unpack(en+'HHIIIIIHHHHHH', d[16:52])
    shs = []
    for i in range(e_shnum):
        off = e_shoff + i*e_shentsize
        shs.append(struct.unpack(en+'IIIIIIIIII', d[off:off+40]))
    stro = shs[e_shstrndx][4]
    def nm(o):
        e = d.index(b'\0', stro+o); return d[stro+o:e].decode()
    out = []
    for s in shs:
        name,typ,flags,addr,off,size = s[0],s[1],s[2],s[3],s[4],s[5]
        if flags & 2:  # SHF_ALLOC
            data = b'' if typ == 8 else d[off:off+size]
            out.append((nm(name), typ, addr, size, data))
    phs = []
    for i in range(e_phnum):
        off = e_phoff + i*e_phentsize
        p = struct.unpack(en+'IIIIIIII', d[off:off+32])
        if p[0] == 1:
            phs.append((p[2], p[3], p[4], p[5], d[p[1]:p[1]+p[4]]))
    return e_entry, out, phs
def summary(path):
    e, secs, phs = sections(path)
    h = hashlib.sha256()
    h.update(struct.pack('<I', e))
    for (n,t,a,sz,data) in sorted(secs, key=lambda x:(x[2],x[0])):
        h.update(n.encode()+struct.pack('<IIII',t,a,sz,len(data))+data)
    hp = hashlib.sha256()
    for p in phs: hp.update(struct.pack('<IIII',*p[:4])+p[4])
    return h.hexdigest()[:16], hp.hexdigest()[:16], {n:(a,sz) for (n,t,a,sz,data) in secs}
if __name__ == '__main__':
    if sys.argv[1] == 'cmp':
        a = summary(sys.argv[2]); b = summary(sys.argv[3])
        print('SECT', 'SAME' if a[0]==b[0] else 'DIFF', 'PHDR', 'SAME' if a[1]==b[1] else 'DIFF', sys.argv[2], sys.argv[3])
        if a[0]!=b[0]:
            for n in sorted(set(a[2])|set(b[2])):
                if a[2].get(n)!=b[2].get(n): print('   ', n, a[2].get(n), b[2].get(n))
    else:
        for p in sys.argv[2:]:
            s = summary(p)
            print(p, s[0], s[1])
            for n,(a,sz) in sorted(s[2].items(), key=lambda x:x[1][0]):
                print('   %-24s 0x%08x %7d' % (n,a,sz))
