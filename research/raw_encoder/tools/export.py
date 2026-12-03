#!/usr/bin/env python3
"""NRF2 to calibrated DNG, RAW16LE, or FFV1 mosaic archival (not display video)."""
import argparse, json, os, subprocess, shutil, sys, hashlib
from pathlib import Path
from fractions import Fraction
import numpy as np
import neon2 as n

def rational(v):
    f=Fraction(str(v)).limit_denominator(1000000)
    if not -(2**31)<=f.numerator<2**31 or f.denominator>=2**31:raise ValueError('rational range')
    return f.numerator,f.denominator

def rats(v):return tuple(x for a in v for x in rational(a))

def tags(m,cal):
    matrix=cal['color_matrix1'];neutral=cal['as_shot_neutral'];black=cal['black'];white=cal['white'];model=cal['model'];illum=cal['illuminant1']
    if not cal.get('provenance') or not model or len(matrix)!=9 or len(neutral)!=3 or not all(np.isfinite([*matrix,*neutral,black,white])) or min(neutral)<=0 or not 0<=black<white<(1<<m.bits) or abs(np.linalg.det(np.array(matrix).reshape(3,3)))<1e-8 or not isinstance(white,int) or illum not in (17,18,19,20,21,22,23,24):raise ValueError('invalid calibration')
    # Coordinates are relative to the stored raster, not an assumed sensor crop.
    area=cal.get('active_area',[0,0,m.h,m.w]); origin=cal.get('default_crop_origin',[0,0]); size=cal.get('default_crop_size',[area[3]-area[1],area[2]-area[0]] if len(area)==4 else [])
    if len(area)!=4 or len(origin)!=2 or len(size)!=2 or any(type(v) is not int for v in [*area,*origin,*size]):raise ValueError('invalid crop types')
    top,left,bottom,right=area;x,y=origin;cw,ch=size
    if not (0<=top<bottom<=m.h and 0<=left<right<=m.w and 0<=x and 0<=y and 0<cw<=right-left-x and 0<ch<=bottom-top-y):raise ValueError('invalid crop bounds')
    stored_pat=[(0,1,1,2),(1,0,2,1),(2,1,1,0),(1,2,0,1)][m.cfa]
    # DNG CFA origin is ActiveArea top-left; NRF2 CFA origin is stored raster.
    pat=tuple(stored_pat[((top+dy)%2)*2+(left+dx)%2] for dy in range(2) for dx in range(2))
    return [(33421,'H',2,(2,2),False),(33422,'B',4,pat,False),(50829,'I',4,tuple(area),False),(50719,'I',2,tuple(origin),False),(50720,'I',2,tuple(size),False),(50706,'B',4,(1,4,0,0),False),(50707,'B',4,(1,1,0,0),False),(50708,'s',0,model,False),(50710,'B',3,(0,1,2),False),(50711,'H',1,1,False),(50714,'2I',1,rats([black]),False),(50717,'I',1,white,False),(50721,'2i',9,rats(matrix),False),(50728,'2I',3,rats(neutral),False),(50778,'H',1,illum,False),(51044,'2i',1,(m.fps_n,m.fps_d),False)]

def export(sources,dst,kind,cal=None,limit=None):
    infos=[n.validate(s) for s in sources];infos0=infos[0];m=n.Mode(**infos0['mode']);previous=None
    for v in infos:
        if v['session']!=infos0['session'] or v['mode']!=infos0['mode'] or (previous and (v['segment']<=previous['segment'] or v['first_seq']<=previous['last_seq'] or v['first_ns']<=previous['last_ns'])):raise ValueError('mixed or misordered session')
        previous=v
    if kind=='dng':
        import tifffile as tf
        t=tags(m,cal)
    if kind=='ffv1' and not shutil.which('ffmpeg'):raise ValueError('ffmpeg missing')
    dst.mkdir(exist_ok=False);result=[];raw=None;proc=None;digest=hashlib.sha256();last=None
    try:
        if kind=='raw16':raw=(dst/'mosaic.raw16le').open('xb')
        if kind=='ffv1':
            # Matroska has a CFR timeline; refuse gaps or variable frame timestamps rather than conceal them.
            if any(b['first_seq']!=a['last_seq']+1 for a,b in zip(infos,infos[1:])):raise ValueError('FFV1 CFR cannot represent missing frames; use DNG/raw16 + manifest')
            proc=subprocess.Popen(['ffmpeg','-v','error','-n','-f','rawvideo','-pixel_format','gray16le','-video_size',f'{m.w}x{m.h}','-framerate',f'{m.fps_n}/{m.fps_d}','-i','pipe:0','-c:v','ffv1','-level','3','-g','1','-pix_fmt','gray16le',str(dst/'mosaic.mkv')],stdin=subprocess.PIPE)
        for path in sources:
            for r,p in n.scan(path):
                if r.type!=2:continue
                if limit is not None and len(result)>=limit:break
                a=n.decode(m,p);b=a.astype('<u2',copy=False).tobytes();digest.update(b)
                if kind=='dng':
                    name=f'frame_{r.seq:012}.dng';tf.imwrite(dst/name,a,photometric=32803,compression=None,metadata=None,byteorder='<',extratags=t,description='Neon mosaic; capture timestamps/calibration in sequence.json; source codec '+str(m.codec))
                    with tf.TiffFile(dst/name) as f:
                        if not np.array_equal(f.asarray(),a):raise ValueError('DNG pixel mismatch')
                elif kind=='raw16':name='mosaic.raw16le';raw.write(b)
                else:
                    if last is not None and (r.seq!=last.seq+1 or abs((r.ns-first_ns)*m.fps_n-(r.seq-first_seq)*1000000000*m.fps_d)>m.fps_n*2):raise ValueError('non-CFR timestamps; use DNG or raw16')
                    if last is None:first_ns=r.ns;first_seq=r.seq
                    name='mosaic.mkv';proc.stdin.write(b);last=r
                result.append({'file':name,'seq':r.seq,'timestamp_ns':r.ns,'decoded_sha256':hashlib.sha256(b).hexdigest(),'source_segment':r.segment})
        if proc:
            proc.stdin.close()
            if proc.wait():raise ValueError('FFV1 encode failed')
            # Separate decoder confirms archival pixels, streaming to avoid huge RAM.
            dec=subprocess.Popen(['ffmpeg','-v','error','-i',str(dst/'mosaic.mkv'),'-f','rawvideo','-pix_fmt','gray16le','pipe:1'],stdout=subprocess.PIPE);d=hashlib.sha256()
            for chunk in iter(lambda:dec.stdout.read(1024*1024),b''):d.update(chunk)
            if dec.wait() or d.hexdigest()!=digest.hexdigest():raise ValueError('FFV1 pixel mismatch')
        if raw:raw.flush();os.fsync(raw.fileno())
    finally:
        if raw:raw.close()
        if proc and proc.poll() is None:proc.kill();proc.wait()
    manifest={'mode':infos0['mode'],'source_lossless':m.codec in (1,2),'max_quantization_error':((1<<m.param)-1 if m.codec==3 else (((1<<m.bits)-1+((1<<m.param)-2))//((1<<m.param)-1))//2 if m.codec==4 else 0),'format':kind,'calibration':cal,'frames':result,'source_segments':infos,'decoded_stream_sha256':digest.hexdigest(),'timing':'Original capture timestamps in manifest. No invented SMPTE timecode or audio.'}
    with (dst/'sequence.json').open('x') as f:json.dump(manifest,f,indent=2)
    return len(result)

def main():
    p=argparse.ArgumentParser();p.add_argument('destination',type=Path);p.add_argument('sources',type=Path,nargs='+');p.add_argument('--format',choices=['dng','raw16','ffv1'],default='dng');p.add_argument('--calibration',type=Path);p.add_argument('--synthetic-test',action='store_true');p.add_argument('--limit',type=int);a=p.parse_args()
    if a.limit is not None and a.limit<1:p.error('limit must be positive')
    if a.format=='dng' and bool(a.calibration)==a.synthetic_test:p.error('DNG requires exactly one calibration source or --synthetic-test')
    cal=json.loads(a.calibration.read_text()) if a.calibration else None
    if a.synthetic_test:cal={'model':'Neon synthetic only','black':0,'white':(1<<n.validate(a.sources[0])['mode']['bits'])-1,'color_matrix1':[1,0,0,0,1,0,0,0,1],'as_shot_neutral':[1,1,1],'illuminant1':21,'provenance':'SYNTHETIC ONLY; NOT PANASONIC'}
    print('exported',export(a.sources,a.destination,a.format,cal,a.limit),'frames')
if __name__=='__main__':main()
