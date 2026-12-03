#!/usr/bin/env python3
"""Independent bounded reader/recovery for NRF2. Never writes to an existing path."""
import argparse, dataclasses, json, os, struct, zlib, hashlib
from pathlib import Path
H=96; MAX=64*1024*1024; MAX_RECORDS=1_000_000
FMT=struct.Struct('<4sHHIQ9I2Q6I')
assert FMT.size==H
@dataclasses.dataclass(frozen=True)
class Mode:
    w:int; h:int; bits:int; cfa:int; fps_n:int; fps_d:int; codec:int; param:int
    def bound(self):
        if not (0<self.w<=16384 and self.w%2==0 and 0<self.h<=16384 and 8<=self.bits<=16 and 0<=self.cfa<4 and self.fps_n and self.fps_d and self.w*self.h*2<=MAX): raise ValueError('geometry')
        n=self.w*self.h
        if self.codec==3 and 1<=self.param<self.bits: return (n*(self.bits-self.param)+7)//8
        if self.codec==4 and 2<=self.param<=8 and self.param<self.bits:
            full,tail=divmod(self.w,64);return self.h*(full*(8+8*self.param)+(8+(tail*self.param+7)//8 if tail else 0))
        if self.param or self.codec not in (1,2): raise ValueError('unsupported codec/parameter')
        return (n*self.bits+7)//8+(self.codec==2)
@dataclasses.dataclass(frozen=True)
class Record:
    type:int; session:int; segment:int; mode:Mode; seq:int; ns:int; size:int; crc:int; count:int; offset:int=0

def crc(b): return zlib.crc32(b)&0xffffffff

def header(r):
    m=r.mode; b=FMT.pack(b'NRF2',2,r.type,H,r.session,r.segment,m.w,m.h,m.bits,m.cfa,m.fps_n,m.fps_d,m.codec,m.param,r.seq,r.ns,r.size,r.crc,0,r.count,0,0)
    return b[:92]+struct.pack('<I',crc(b[:92]))

def parse(b,off=0):
    if len(b)!=H: raise ValueError('short header')
    magic,v,t,h,s,seg,w,ht,bits,cfa,fn,fd,co,pa,seq,ns,n,pc,flags,count,res,hc=FMT.unpack(b)
    if (magic,v,h)!=(b'NRF2',2,H) or t not in (1,2,3) or not s or flags or res or crc(b[:92])!=hc: raise ValueError('header')
    m=Mode(w,ht,bits,cfa,fn,fd,co,pa); bound=m.bound()
    if t==2:
        if not 0<n<=bound or (co!=2 and n!=bound): raise ValueError('payload size')
    elif n or pc or (t==1 and count): raise ValueError('control record')
    return Record(t,s,seg,m,seq,ns,n,pc,count,off)

def load(f,off,end):
    if end-off<H: raise ValueError('short header')
    f.seek(off); r=parse(f.read(H),off)
    if r.size>end-off-H: raise ValueError('short payload')
    p=f.read(r.size)
    if len(p)!=r.size or crc(p)!=r.crc: raise ValueError('payload CRC')
    return r,p

def scan(path,recover=False):
    """Yield CRC-valid records. Strict mode does not silently resynchronize.
    Recovery searches in 1 MiB chunks; candidate header CRC + payload CRC checked."""
    with open(path,'rb') as f:
        end=os.fstat(f.fileno()).st_size; off=0; found=0
        while off<end:
            try:r,p=load(f,off,end)
            except ValueError:
                if not recover: raise
                f.seek(off+1); b=f.read(min(1024*1024,end-off-1)); i=b.find(b'NRF2')
                if i<0:
                    if len(b)<4: break
                    off+=len(b)-2
                else:off+=i+1
                continue
            found+=1
            if found>MAX_RECORDS: raise ValueError('record limit')
            yield r,p; off+=H+r.size

def unpack_bits(data,count,bits):
    if len(data)!=(count*bits+7)//8: raise ValueError('packed size')
    result=[]; acc=0; avail=0; pos=0; mask=(1<<bits)-1
    for _ in range(count):
        while avail<bits: acc|=data[pos]<<avail;pos+=1;avail+=8
        result.append(acc&mask);acc>>=bits;avail-=bits
    if acc or pos!=len(data): raise ValueError('padding')
    return result

def unpack_array(p,n,bits):
    import numpy as np
    if len(p)!=(n*bits+7)//8:raise ValueError('packed size')
    if n*bits%8 and p[-1]>>(n*bits%8):raise ValueError('padding')
    a=np.frombuffer(p,dtype=np.uint8)
    if bits==16:return np.frombuffer(p,dtype='<u2').copy()
    if bits==8:return a.astype(np.uint16)
    if bits==12 and n%2==0:
        t=a.reshape(-1,3).astype(np.uint16);out=np.empty(n,np.uint16)
        out[::2]=t[:,0]|((t[:,1]&15)<<8);out[1::2]=(t[:,1]>>4)|(t[:,2]<<4);return out
    out=np.empty(n,np.uint16);pad=np.pad(a,(0,2))
    for i in range(0,n,262144):
        b=np.arange(i,min(i+262144,n),dtype=np.int64)*bits;j=b//8;v=pad[j].astype(np.uint32)|(pad[j+1].astype(np.uint32)<<8)|(pad[j+2].astype(np.uint32)<<16)
        out[i:i+len(j)]=(v>>(b%8))&((1<<bits)-1)
    return out

def decode(m,p):
    import numpy as np
    n=m.w*m.h; bound=m.bound()
    if not 0<len(p)<=bound: raise ValueError('payload size')
    if m.codec in (1,3):
        bits=m.bits-(m.param if m.codec==3 else 0)
        a=unpack_array(p,n,bits)
        return (a<<m.param).reshape(m.h,m.w)
    if m.codec==4:
        if len(p)!=bound:raise ValueError('adaptive size')
        out=np.empty(n,np.uint16);pos=off=0;maximum=(1<<m.bits)-1;levels=(1<<m.param)-1
        for y in range(m.h):
            for x in range(0,m.w,64):
                z=min(64,m.w-x);lo0,step0,lo1,step1=struct.unpack_from('<4H',p,pos);pos+=8;lo=(lo0,lo1);step=(step0,step1)
                if any(a>maximum or b>(maximum-a+levels-1)//levels for a,b in zip(lo,step)):raise ValueError('adaptive range')
                l=(z*m.param+7)//8;qs=unpack_bits(p[pos:pos+l],z,m.param);pos+=l
                for i,q in enumerate(qs):
                    if not step[i&1] and q:raise ValueError('constant block code')
                    out[off+i]=min(maximum,lo[i&1]+q*step[i&1])
                off+=z
        return out.reshape(m.h,m.w)
    if p[0]==0:return unpack_array(p[1:],n,m.bits).reshape(m.h,m.w)
    if p[0]!=1: raise ValueError('codec tag')
    out=np.empty(n,np.uint16); pos=1; off=0; maximum=(1<<m.bits)-1
    for y in range(m.h):
        for x in range(0,m.w,32):
            z=min(32,m.w-x)
            if pos>=len(p): raise ValueError('block header')
            k=p[pos];pos+=1
            if k==255:
                l=(z*m.bits+7)//8; vals=unpack_bits(p[pos:pos+l],z,m.bits);pos+=l
            else:
                if k>m.bits+1: raise ValueError('block width')
                # Independent per-bit extraction; block starts byte aligned.
                nb=2*m.bits+(z-2)*k;l=(nb+7)//8
                if l>len(p)-pos: raise ValueError('block truncation')
                a=int.from_bytes(p[pos:pos+l],'little');pos+=l
                if a>>nb: raise ValueError('block padding')
                vals=[]
                for i in range(z):
                    bits=m.bits if i<2 else k;v=a&((1<<bits)-1);a>>=bits
                    if i>=2:v=vals[i-2]+(-((v+1)//2) if v&1 else v//2)
                    if not 0<=v<=maximum: raise ValueError('residual')
                    vals.append(v)
            out[off:off+z]=vals;off+=z
    if pos!=len(p):raise ValueError('trailing codec bytes')
    return out.reshape(m.h,m.w)

def validate(path,deep=False):
    start=last=None; n=0; ended=False
    for r,p in scan(path):
        if ended: raise ValueError('trailing records')
        if start is None:
            if r.type!=1: raise ValueError('missing begin')
            start=r;continue
        if (r.session,r.segment,r.mode)!=(start.session,start.segment,start.mode): raise ValueError('identity mismatch')
        if r.type==2:
            if r.count!=n or r.seq!=start.seq+n or (not n and r.ns!=start.ns) or (last and r.ns<=last.ns): raise ValueError('frame sequence/timestamp')
            if deep:decode(r.mode,p)
            n+=1;last=r
        elif r.type==3:
            if not last or (r.count,r.seq,r.ns)!=(n,last.seq,last.ns):raise ValueError('end mismatch')
            ended=True
        else:raise ValueError('duplicate begin')
    if not ended:raise ValueError('uncommitted segment')
    return {'session':start.session,'segment':start.segment,'frames':n,'first_seq':start.seq,'last_seq':last.seq,'first_ns':start.ns,'last_ns':last.ns,'mode':dataclasses.asdict(start.mode),'sha256':file_hash(path)}

def file_hash(path):
    with open(path,'rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def repair(src,dst):
    """Recovery creates independent segments for contiguous runs, retains sequence/timestamps.
    No output is opened until the first valid frame; existing destination rejected."""
    dst=Path(dst);dst.mkdir(exist_ok=False); out=None; last=None; count=0; files=[]; total=0; ident=None; gaps=[]
    def end():
        nonlocal out
        if out:
            out.write(header(dataclasses.replace(last,type=3,segment=len(files)-1,count=count,size=0,crc=0)));out.flush();os.fsync(out.fileno());out.close();out=None
    try:
        for r,p in scan(src,True):
            if r.type!=2:continue
            try:decode(r.mode,p)
            except ValueError:continue
            if ident is None:ident=(r.session,r.segment,r.mode)
            if (r.session,r.segment,r.mode)!=ident:continue
            if last and (r.seq<=last.seq or r.ns<=last.ns):continue
            if last and r.seq!=last.seq+1:gaps.append([last.seq+1,r.seq-1]);end()
            if out is None:
                path=dst/f'part_{len(files):06}.nr2';out=path.open('xb');files.append(path);count=0
                out.write(header(dataclasses.replace(r,type=1,segment=len(files)-1,count=0,size=0,crc=0)))
            out.write(header(dataclasses.replace(r,segment=len(files)-1,count=count)));out.write(p);last=r;count+=1;total+=1
        end()
    finally:
        if out:out.close()
    if not total:raise ValueError('no recoverable frames')
    result={'source_sha256':file_hash(src),'frames':total,'gaps':gaps,'segments':[validate(p) for p in files]}
    with (dst/'recovery.json').open('x') as f:json.dump(result,f,indent=2);f.flush();os.fsync(f.fileno())
    return result

def main():
    p=argparse.ArgumentParser();sub=p.add_subparsers(dest='cmd',required=True);v=sub.add_parser('validate');v.add_argument('path',type=Path);v.add_argument('--deep',action='store_true');r=sub.add_parser('repair');r.add_argument('source',type=Path);r.add_argument('destination',type=Path);a=p.parse_args()
    print(json.dumps(validate(a.path,a.deep) if a.cmd=='validate' else repair(a.source,a.destination),indent=2))
if __name__=='__main__':main()
