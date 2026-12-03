#!/usr/bin/env python3
"""Migrate validated S5RAW v1 to NRF2 via the portable C replay tool.
Original capture timestamps and 12-bit mosaic preserved for codecs 1 and 2.
The original v1 file is never modified. Temporary workspace uses raw16 capacity."""
import argparse,sys,tempfile,subprocess
from pathlib import Path
import numpy as np
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'legacy'));import s5raw_container as s
import neon2 as n
def main():
 p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path);p.add_argument('--replay',type=Path,default=ROOT/'build/neon_replay_linux_host');p.add_argument('--codec',type=int,choices=(1,2),default=1);p.add_argument('--session',type=int,required=True);a=p.parse_args()
 sb,errors=s.validate(a.source)
 if errors:raise ValueError(errors)
 if not sb['frame_count']:raise ValueError('empty v1 recording')
 m=s.spec_from_sb(sb)
 with tempfile.TemporaryDirectory() as td:
  raw=Path(td)/'frames.raw';ts=Path(td)/'frames.tsv'
  with a.source.open('rb') as f,raw.open('xb') as o,ts.open('x') as t:
   for i in range(sb['frame_count']):
    fr,err=s.read_frame(a.source,m,i,sb['first_frame'],sb['frame_record'])
    if err:raise ValueError(err)
    f.seek(fr['offset']+s.FH_SIZE);data=f.read(m.payload_bytes);o.write(n.unpack_array(data,m.width*m.height,12).astype('<u2').tobytes());t.write(f'{fr["seq"]} {fr["ts"]}\n')
  subprocess.run([str(a.replay.resolve()),str(raw),str(ts),str(a.destination),str(m.width),str(m.height),'12',str(m.bayer),str(m.fps_num),str(m.fps_den),'0',str(a.codec),'0',str(a.session)],check=True)
if __name__=='__main__':main()
