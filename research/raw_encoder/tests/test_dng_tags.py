import sys,tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import export,neon2 as n,numpy as np,tifffile as tf
m=n.Mode(64,32,12,0,24,1,1,0)
cal={'model':'synthetic','black':0,'white':4095,'color_matrix1':[1,0,0,0,1,0,0,0,1],'as_shot_neutral':[1,1,1],'illuminant1':21,'provenance':'synthetic'}
a=np.arange(m.w*m.h,dtype=np.uint16).reshape(m.h,m.w)
with tempfile.TemporaryDirectory() as d:
 for i,(area,origin,size,cfa) in enumerate([([0,0,32,64],[0,0],[64,32],(0,1,1,2)),([1,1,31,63],[2,3],[59,26],(2,1,1,0)),([1,0,32,64],[0,0],[64,31],(1,2,0,1))]):
  p=Path(d)/f'{i}.dng';c=dict(cal,active_area=area,default_crop_origin=origin,default_crop_size=size)
  tf.imwrite(p,a,photometric=32803,metadata=None,extratags=export.tags(m,c))
  with tf.TiffFile(p) as f:
   t=f.pages[0].tags;assert tuple(t[50829].value)==tuple(area);assert tuple(t[50719].value)==tuple(origin);assert tuple(t[50720].value)==tuple(size);assert tuple(t[33422].value)==cfa;assert np.array_equal(f.asarray(),a)
 for bad in [dict(active_area=[0,0,33,64]),dict(default_crop_origin=[-1,0]),dict(default_crop_size=[65,32]),dict(active_area=[0,0,32]),dict(default_crop_origin=[0.5,0])]:
  try:export.tags(m,dict(cal,**bad))
  except ValueError:pass
  else:raise AssertionError(bad)
print('DNG full raster, odd ActiveArea CFA phase, crop bounds and exact pixels PASS')
