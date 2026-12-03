import ctypes as c, numpy as np, sys, time, json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'));import neon2 as n
P=c.c_void_p;S=c.c_size_t
class Mode(c.Structure):_fields_=[(i,c.c_uint32) for i in ['w','h','bits','cfa','fps_n','fps_d','codec','param']]
B=c.CFUNCTYPE(S,c.POINTER(Mode));E=c.CFUNCTYPE(S,c.POINTER(Mode),P,P,S);D=c.CFUNCTYPE(c.c_int,c.POINTER(Mode),P,S,P,S)
class Codec(c.Structure):_fields_=[('abi',c.c_uint32),('id',c.c_uint32),('flags',c.c_uint32),('bound',B),('encode',E),('decode',D)]
lib=c.CDLL(sys.argv[1]); codecs=[Codec.in_dll(lib,'n_'+k+'_codec') for k in ('raw','block','quant','adapt')];rng=np.random.default_rng(42)
def run(w,h,bits,k,param,a,deep=True):
 m=Mode(w,h,bits,0,48,1,k,param);py=n.Mode(w,h,bits,0,48,1,k,param);co=codecs[k-1];a=np.ascontiguousarray(a,dtype=np.uint16);o=np.empty(co.bound(c.byref(m)),np.uint8);assert len(o)==py.bound();d=np.empty_like(a)
 t=time.perf_counter();z=co.encode(c.byref(m),a.ctypes.data,o.ctypes.data,o.size);ms=(time.perf_counter()-t)*1000
 assert z and z<=o.size and co.decode(c.byref(m),o.ctypes.data,z,d.ctypes.data,d.size)
 expected=(a>>param)<<param if k==3 else a
 if k==4:
  # Worst possible full-range quantization error (actual local steps usually much smaller).
  bound=(((1<<bits)-1+((1<<param)-2))//((1<<param)-1))//2
  assert np.max(np.abs(a.astype(np.int32)-d.astype(np.int32)))<=bound
 else:assert np.array_equal(expected,d)
 if deep:assert np.array_equal(n.decode(py,o[:z].tobytes()),d)
 assert not co.decode(c.byref(m),o.ctypes.data,z-1,d.ctypes.data,d.size)
 assert not co.decode(c.byref(m),o.ctypes.data,z,d.ctypes.data,d.size-1)
 o2=np.empty_like(o);z2=co.encode(c.byref(m),a.ctypes.data,o2.ctypes.data,o2.size);assert z2==z and np.array_equal(o[:z],o2[:z])
 return z,ms,float(np.sqrt(np.mean((a.astype(np.float64)-d)**2)))
for i in range(300):
 w=int(rng.integers(1,60))*2;h=int(rng.integers(1,10));bits=int(rng.integers(8,17));a=rng.integers(0,1<<bits,(h,w),dtype=np.uint16)
 if i%3==0:a[:]=17
 for k in (1,2,3,4):run(w,h,bits,k,3 if k>=3 else 0,a)
print('1200 randomized codec round trips, independent Python decode, truncation/capacity/determinism PASS',flush=True)
w,h=2048,1080;y,x=np.indices((h,w));base=512+(x//2)%2000+(y%2)*200+(x%2)*100
results=[]
for name,sigma in [('smooth',0),('noise4',4),('noise16',16),('noise64',64),('uniform',None)]:
 metrics={k:[] for k in (1,2,3,4)}
 for i in range(20):
  a=rng.integers(0,4096,(h,w),dtype=np.uint16) if sigma is None else np.clip(base+i+(rng.normal(0,sigma,(h,w)) if sigma else 0),0,4095).astype(np.uint16)
  for k in metrics:metrics[k].append(run(w,h,12,k,4 if k>=3 else 0,a,deep=False))
 for k,v in metrics.items():
  minimum=min(w*h*1.5/z for z,ms,e in v);maximum=max(ms for z,ms,e in v);rmse=max(e for z,ms,e in v);psnr=20*np.log10(4095/rmse) if rmse else None
  r={'pattern':name,'codec':k,'frames':20,'min_ratio':minimum,'max_encode_ms':maximum,'max_rmse':rmse,'min_psnr_db':psnr,'fits_48p_encode_only':maximum<1000/48};results.append(r);print(json.dumps(r),flush=True)
Path(sys.argv[2]).write_text(json.dumps(results,indent=2));print('400 full-size encodes and exact/bounded-loss checks PASS')
