"""Chi dung khi build tren WSL2: lay CRC dung cua cac symbol tu module co san
cua kernel dang chay va va vao Module.symvers (kernel WSL build bang gcc khac).

    sudo python3 tools/wsl_fix_symvers.py <cay-kernel>/Module.symvers
"""
import os, re, struct, subprocess, sys, lzma
root = f"/lib/modules/{os.uname().release}"
crc = {}
def sections(data):
    # ELF64 little endian
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    hdrs = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i*shentsize) for i in range(shnum)]
    stro = hdrs[shstrndx][4]
    for h in hdrs:
        name = data[stro + h[0]: data.index(b"\0", stro + h[0])].decode()
        yield name, data[h[4]:h[4]+h[5]]
for dp, _, fs in os.walk(root):
    for f in fs:
        p = os.path.join(dp, f)
        if f.endswith(".ko"): d = open(p,"rb").read()
        elif f.endswith(".ko.xz"): d = lzma.open(p).read()
        elif f.endswith(".ko.zst"):
            d = subprocess.run(["zstd","-dc",p],capture_output=True).stdout
        else: continue
        for n, s in sections(d):
            if n == "__versions":
                for off in range(0, len(s), 64):
                    c = struct.unpack_from("<Q", s, off)[0]
                    sym = s[off+8:off+64].split(b"\0")[0].decode()
                    crc[sym] = c
print("symbols with known crc:", len(crc), file=sys.stderr)
sv = sys.argv[1]
out, changed = [], 0
for line in open(sv):
    parts = line.rstrip("\n").split("\t")
    if parts[1] in crc and int(parts[0],16) != crc[parts[1]]:
        parts[0] = "0x%08x" % crc[parts[1]]; changed += 1
    out.append("\t".join(parts))
open(sv,"w").write("\n".join(out)+"\n")
print("patched", changed, "module_layout" , "0x%08x" % crc.get("module_layout",0), file=sys.stderr)
