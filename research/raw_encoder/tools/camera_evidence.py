#!/usr/bin/env python3
"""Offline consistency checker for evidence from a physical camera run.
It cannot authenticate hardware provenance; a complete result still needs human review."""
import argparse,json,math,sys
from pathlib import Path
import neon2 as n
REQUIRED=('readout_confirmed','completed_buffer_lease_confirmed','dma_coherency_confirmed','bayer_alignment_confirmed','dfs_context_confirmed','stock_preview_ok','no_isp_errors','no_thermal_warning','no_persistent_writes')
def check(manifest,root):
 errors=[];notes=[]
 def require(ok,message):
  if not ok:errors.append(message)
 if manifest.get('source')!='physical_camera':errors.append('synthetic or unspecified source cannot qualify a camera gate')
 require(manifest.get('model')=='DC-S5M2','model must be DC-S5M2');require(manifest.get('firmware')=='3.7','firmware must match audited 3.7 build')
 require(manifest.get('gate') in ('C2','C3','C4','C5'),'gate must be C2/C3/C4/C5 (other gates are separate evidence)')
 for key in REQUIRED:require(manifest.get(key) is True,key+' missing/false')
 for key in ('register_before','register_after','timing_log','build_sha256','calibration_provenance','card_model','operator_notes'):
  require(bool(manifest.get(key)),key+' missing')
 def path(name):
  p=(root/name).resolve();p.relative_to(root.resolve());return p
 infos=[]
 for item in manifest.get('segments',[]):
  try:
   p=path(item['file']);v=n.validate(p,True);require(v['sha256']==item['sha256'],'segment hash mismatch');infos.append(v)
  except (ValueError,OSError,KeyError,TypeError) as e:errors.append('segment invalid: '+str(e))
 if not infos:return {'eligible_for_manual_review':False,'errors':errors+['no validated segments'],'notes':notes}
 first=infos[0];mode=n.Mode(**first['mode']);last=None;frames=0
 for v in infos:
  require(v['session']==first['session'] and v['mode']==first['mode'],'session/mode mismatch')
  if last:require(v['segment']==last['segment']+1 and v['first_seq']==last['last_seq']+1 and v['first_ns']>last['last_ns'],'segment gap or ordering')
  last=v;frames+=v['frames']
 require(manifest.get('mode')==first['mode'],'manifest mode differs from clip');require(manifest.get('frames_dropped')==0,'dropped frames not zero')
 try:
  expected=frames*mode.fps_d/mode.fps_n;observed=(last['last_ns']-first['first_ns'])/1e9
  require(abs(observed-(frames-1)*mode.fps_d/mode.fps_n)<=max(.002,expected*.005),'timestamp span outside 0.5% cadence tolerance')
  target={'C2':1,'C3':24,'C4':math.ceil(10*mode.fps_n/mode.fps_d),'C5':math.ceil(60*mode.fps_n/mode.fps_d)}.get(manifest.get('gate'),1);require(frames>=target,'insufficient frames')
  if manifest.get('gate') in ('C4','C5'):
   required=manifest.get('peak_payload_MBps',0)*1.03*1.2;require(required>0,'peak payload rate missing');require(manifest.get('sustained_write_MBps',0)>=required,'storage headroom below 20% including 3% overhead');require(0<manifest.get('max_encode_ms',0)<1000*mode.fps_d/mode.fps_n,'encode latency outside frame budget');require(manifest.get('max_record_write_ms',float('inf'))<=100,'record write exceeds 100 ms');require(manifest.get('queue_high_water',-1)<=manifest.get('queue_capacity',-2) and manifest.get('queue_high_water',0)>0,'queue telemetry missing/out of bounds')
 except (TypeError,ValueError,ZeroDivisionError) as e:errors.append('invalid telemetry: '+str(e))
 if mode.codec in (3,4):notes.append('Lossy mode: image quality not evaluated; not lossless.')
 notes.append('This verifies file consistency and reported measurements only; it cannot prove the evidence was produced by a physical camera.')
 return {'eligible_for_manual_review':not errors,'errors':errors,'notes':notes,'frames':frames,'mode':first['mode']}
def main():
 p=argparse.ArgumentParser();p.add_argument('manifest',type=Path);a=p.parse_args();d=check(json.loads(a.manifest.read_text()),a.manifest.parent);print(json.dumps(d,indent=2));sys.exit(0 if d['eligible_for_manual_review'] else 1)
if __name__=='__main__':main()
