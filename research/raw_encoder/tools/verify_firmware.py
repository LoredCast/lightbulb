#!/usr/bin/env python3
"""Read-only full-dump + reviewed 392-byte patch identity check; never contacts USB."""
import argparse, hashlib, subprocess, tempfile, tarfile, pathlib, shutil, json
P=pathlib.Path; ROOT=P(__file__).resolve().parents[1]
L=ROOT/'research/s5ii_verification_core_lite_2026-11-28'; REPO=L/'repo/s5ii_lantern'; EXPECT='bff993cd0ca05b68e508b1fcc0807e52e06a1b687ed8d1aa9629f829cd1e3727'
DUMP='./repo/research/evidence/rtdump_full_2026-11-28/rtdump.bin'; RANGES=DUMP.replace('rtdump.bin','s5ii_rtdump_full_ranges.json')
def run(cmd,**kw):subprocess.run(cmd,check=True,**kw)
def main():
 p=argparse.ArgumentParser();p.add_argument('--full-archive',type=P);p.add_argument('--out',type=P,required=True);a=p.parse_args();a.out.mkdir(exist_ok=False)
 run(['python3',str(L/'transfer_evidence/verify_patch_evidence.py')]);
 with tempfile.TemporaryDirectory() as td:
  t=P(td);obj=t/'patch.o';binary=t/'patch.bin';run(['clang','--target=aarch64-none-elf','-c',str(REPO/'patches/prores_raw_patch.S'),'-o',str(obj)]);run(['llvm-objcopy','-O','binary',str(obj),str(binary)])
  b=binary.read_bytes();assert len(b)==392 and hashlib.sha256(b).hexdigest()==EXPECT and b==(REPO/'build/prores_raw_patch.bin').read_bytes()
  with (a.out/'patch.disasm.txt').open('x') as f:run(['llvm-objdump','-d',str(obj)],stdout=f)
  print('Reviewed exact binary identity PASS; no semantic acceptance of changed binaries; no runtime safety claim')
  if a.full_archive:
   # Extract only known filenames from the user-supplied original archive.
   run(['tar','--zstd','-xf',str(a.full_archive.resolve()),'-C',td,DUMP,RANGES]);r=t/'repo/s5ii_lantern';(r/'tools').mkdir();shutil.copy(REPO/'tools/verify_prores_raw_patch.py',r/'tools');run(['python3',str(r/'tools/verify_prores_raw_patch.py'),'--json',str(a.out.resolve()/'stock_patch_plan.json')]);run(['python3',str(ROOT/'legacy/static_check.py'),str(r)])
  else:print('Full dump not requested; only lite pages verified')
if __name__=='__main__':main()
