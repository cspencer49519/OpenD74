#!/usr/bin/env python3
import struct, sys

fw = open('re/v111/00_FIRMWARE_00200000.bin','rb').read()
TARGETS = {0x15bc, 0xbc15}
USED_END = len(fw.rstrip(b'\xff'))  # 0x16de24

def crc16(data, poly, init, refin, refout, xorout):
    def rb(x,n):
        r=0
        for _ in range(n): r=(r<<1)|(x&1); x>>=1
        return r
    crc=init
    for b in data:
        if refin: b=rb(b,8)
        crc^=b<<8
        for _ in range(8):
            crc = ((crc<<1)^poly) if (crc&0x8000) else (crc<<1)
            crc&=0xffff
    if refout: crc=rb(crc,16)
    return crc^xorout

CRCS = {
 'CCITT-FALSE':(0x1021,0xFFFF,0,0,0), 'XMODEM':(0x1021,0,0,0,0),
 'KERMIT':(0x1021,0,1,1,0), 'X25':(0x1021,0xFFFF,1,1,0xFFFF),
 'ARC':(0x8005,0,1,1,0), 'MODBUS':(0x8005,0xFFFF,1,1,0),
 'USB':(0x8005,0xFFFF,1,1,0xFFFF), 'MAXIM':(0x8005,0,1,1,0xFFFF),
 'DNP':(0x3D65,0,1,1,0xFFFF), 'GENIBUS':(0x1021,0xFFFF,0,0,0xFFFF),
 'MCRF4XX':(0x1021,0xFFFF,1,1,0), 'RIELLO':(0x1021,0xB2AA,1,1,0),
 'AUG-CCITT':(0x1021,0x1D0F,0,0,0), 'BUYPASS':(0x8005,0,0,0,0),
 'CDMA2000':(0xC867,0xFFFF,0,0,0), 'DDS110':(0x8005,0x800D,0,0,0),
 'EN13757':(0x3D65,0,0,0,0xFFFF), 'T10DIF':(0x8BB7,0,0,0,0),
 'TELEDISK':(0xA097,0,0,0,0), 'TMS37157':(0x1021,0x89EC,1,1,0),
}

def sum_variants(data):
    out={}
    out['sum8']=sum(data)&0xffff
    out['sum8_neg']=(-sum(data))&0xffff
    out['sum8_not']=(~sum(data))&0xffff
    w_le=struct.unpack('<%dH'%(len(data)//2),data[:len(data)//2*2])
    w_be=struct.unpack('>%dH'%(len(data)//2),data[:len(data)//2*2])
    out['sum16le']=sum(w_le)&0xffff; out['sum16be']=sum(w_be)&0xffff
    out['sum16le_neg']=(-sum(w_le))&0xffff; out['sum16be_neg']=(-sum(w_be))&0xffff
    # internet checksum (ones complement) 16-bit
    def inet(ws):
        s=sum(ws)
        while s>>16: s=(s&0xffff)+(s>>16)
        return (~s)&0xffff
    out['inet_le']=inet(w_le); out['inet_be']=inet(w_be)
    # xor
    x=0
    for v in w_le: x^=v
    out['xor16le']=x
    # Fletcher-16 / Adler-ish
    a=b=0
    for byte in data: a=(a+byte)%255; b=(b+a)%255
    out['fletcher16']=(b<<8)|a
    import zlib
    out['adler32_lo']=zlib.adler32(data)&0xffff
    out['crc32_lo']=zlib.crc32(data)&0xffff
    out['crc32_hi']=(zlib.crc32(data)>>16)&0xffff
    return out

RANGES = {
 'full':(0,len(fw)), 'from40':(0x40,len(fw)), 'from64':(0x64,len(fw)),
 'from80':(0x80,len(fw)), 'from100':(0x100,len(fw)), 'from200':(0x200,len(fw)),
 'used':(0,USED_END), 'used_from40':(0x40,USED_END), 'used_from64':(0x64,USED_END),
 'used_from80':(0x80,USED_END), 'used_from100':(0x100,USED_END), 'used_from200':(0x200,USED_END),
 'hdr_only':(0,0x100), 'body_100_used':(0x100,USED_END),
}

hits=[]
for rn,(a,b) in RANGES.items():
    for zero in (False,True):
        d=bytearray(fw[a:b])
        if zero:
            # zero the checkbyte+trailer commit area if it falls in range
            for p in range(0x40,0x64):
                if a<=p<b: d[p-a]=0
        d=bytes(d)
        for cn,(poly,init,ri,ro,xo) in CRCS.items():
            v=crc16(d,poly,init,ri,ro,xo)
            if v in TARGETS: hits.append((rn,('FF' if not zero else 'Z0'),cn,hex(v)))
        for sn,v in sum_variants(d).items():
            if v in TARGETS: hits.append((rn,('FF' if not zero else 'Z0'),sn,hex(v)))

print("USED_END",hex(USED_END))
if hits:
    print("MATCHES:")
    for h in hits: print("  ",h)
else:
    print("no match across",len(RANGES),"ranges x",len(CRCS)+16,"algos")
