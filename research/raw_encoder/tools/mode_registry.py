#!/usr/bin/env python3
"""Calculate candidate rates; never infer a live sensor mode from geometry."""
import json,argparse,math
from fractions import Fraction
from pathlib import Path
RATES=[(24000,1001),(24,1),(25,1),(30000,1001),(30,1),(48000,1001),(48,1),(50,1),(60000,1001),(60,1)]
RASTERS=[(1920,1080),(2048,1080),(2560,1440),(2976,1984),(2976,1098),(3840,2160),(5952,3968)]
def row(w,h,bits,fn,fd):
    fps=Fraction(fn,fd);raw=math.ceil(w*h*bits/8);packed=(raw+96)*fps/1000000;tap=w*h*2*fps/1000000;full,tail=divmod(w,64);adapt=h*(full*40+(8+(tail*4+7)//8 if tail else 0));adapt_rate=(adapt+96)*fps/1000000
    return {'id':f'{w}x{h}-{bits}-{fn}_{fd}','width':w,'height':h,'bits':bits,'fps':[fn,fd],'tap_16bit_MBps':float(tap),'packed_NRF2_MBps':float(packed),'raw_payload_MBps':float(raw*fps/1000000),'required_MBps_3pct_overhead_20pct_margin':float(packed)*1.03*1.2,'required_ratio_at_90MBps':float(packed)*1.03*1.2/90,'adaptive4_payload_MBps':float(adapt_rate),'adaptive4_ratio':raw/adapt,'adaptive4_required_MBps_3pct_overhead_20pct_margin':float(adapt_rate)*1.03*1.2,'adaptive4_lossy_max_error_DN':(((1<<bits)-1+14)//15)//2,'period_ms':float(1000/fps),'max_slots_28MiB_normalized_pool':(28*1024*1024)//(w*h*2),'max_slots_28MiB_including_raw_scratch':max(0,(28*1024*1024-raw)//(w*h*2)),'status':'UNTESTED','sensor_readout':'UNVERIFIED','camera_evidence':None,'notes':'High-rate readout gate independent of low-rate; geometry not asserted.' if fps>=47 else 'Candidate only.'}
def main():
    p=argparse.ArgumentParser();p.add_argument('--out',type=Path);a=p.parse_args();rows=[row(w,h,b,fn,fd) for w,h in RASTERS for b in (10,12,14,16) for fn,fd in RATES];s=json.dumps(rows,indent=2)+'\n';a.out.write_text(s) if a.out else print(s)
if __name__=='__main__':main()
