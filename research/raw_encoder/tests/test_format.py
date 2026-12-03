import sys, tempfile, pathlib, dataclasses, random
import numpy as np
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/'tools'));import neon2 as n
root=pathlib.Path(sys.argv[1]);base=root/'raw'/'000000.nr2';data=base.read_bytes();records=list(n.scan(base));assert n.validate(base,True)['frames']==12
assert base.read_bytes()==(root/'short'/'000000.nr2').read_bytes()==(root/'stall'/'000000.nr2').read_bytes()
for case in ('raw','block','quant','adapt','roll','thread'):
 infos=[n.validate(p,True) for p in sorted((root/case).glob('*.nr2'))];assert infos;total=sum(i['frames'] for i in infos);assert total==(240 if case=='thread' else 12),case
 last=None
 for p in sorted((root/case).glob('*.nr2')):
  for r,b in n.scan(p):
   if r.type!=2:continue
   if last is not None:assert r.seq==last+1
   last=r.seq;a=n.decode(r.mode,b);expected=((np.arange(a.size)//2+(r.seq-100)*17+(np.arange(a.size)%2)*200)&4095).reshape(a.shape);
   if r.mode.codec==4:assert np.max(np.abs(a.astype(np.int32)-expected))<=137
   else:
    expected=(expected>>r.mode.param)<<r.mode.param;assert np.array_equal(a,expected)
 print(case,'validated pixels and timestamps',total,'segments',len(infos))
for case in ('removal','zero','full','timeout','thermal'):
 for p in (root/case).glob('*.nr2'):
  try:n.validate(p)
  except ValueError:pass
  else:raise AssertionError(case+' finalized failed segment')
with tempfile.TemporaryDirectory() as td:
 p=pathlib.Path(td);bad=p/'bad';bad.write_bytes(data);rng=random.Random(44)
 for r,b in records:
  for cut in (r.offset,r.offset+1,r.offset+95,r.offset+96,r.offset+96+r.size):
   bad.write_bytes(data[:cut]);actual=[a.seq for a,b in n.scan(bad,True) if a.type==2];expected=[a.seq for a,b in records if a.type==2 and a.offset+96+a.size<=cut];assert actual==expected
 print('all record boundary cuts preserve all complete frames PASS')
 r=records[5][0];b=bytearray(data);b[r.offset+96]^=1;bad.write_bytes(b);res=n.repair(bad,p/'repaired');assert res['frames']==11 and res['gaps']==[[r.seq,r.seq]] and len(res['segments'])==2
 try:n.repair(bad,p/'repaired')
 except FileExistsError:pass
 else:raise AssertionError('overwrote destination')
 b=bytearray(data);b[0]^=1;bad.write_bytes(b);assert n.repair(bad,p/'header_lost')['frames']==12
 for field,value in [('count',99),('seq',999),('ns',0),('size',2**32-1),('mode',dataclasses.replace(r.mode,w=0))]:
  b=bytearray(data);b[r.offset:r.offset+96]=n.header(dataclasses.replace(r,**{field:value}));bad.write_bytes(b)
  try:n.validate(bad,True)
  except ValueError:pass
  else:raise AssertionError(field)
 for i in range(300):
  b=bytearray(data);off=rng.randrange(len(b));b[off]^=rng.randrange(1,256);bad.write_bytes(b)
  try:n.validate(bad,True)
  except ValueError:pass
  else:raise AssertionError('CRC mutation escaped')
 print('gap recovery, header loss, bounds, 300 mutations, no-overwrite PASS')
