#!/usr/bin/env python3
"""Fail early on missing build/test dependencies; report versions, not false reproducibility."""
import argparse, importlib, json, shutil, subprocess, sys, tempfile
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--profile',choices=['full','legacy'],default='full');p.add_argument('--output',type=Path);a=p.parse_args()
commands=['cc','python3','ffmpeg']+(['clang','ld.lld','nm','file'] if a.profile=='full' else [])
versions={'python':sys.version};errors=[]
for cmd in commands:
    if not shutil.which(cmd):errors.append('missing '+cmd);continue
    opt='-version' if cmd=='ffmpeg' else '--version'
    r=subprocess.run([cmd,opt],capture_output=True,text=True);versions[cmd]=(r.stdout or r.stderr).splitlines()[0] if (r.stdout or r.stderr) else 'unknown'
for pkg in ['numpy','tifffile','zlib']:
    try:
        m=importlib.import_module(pkg);versions[pkg]=getattr(m,'__version__',getattr(m,'ZLIB_VERSION','unknown'))
    except ImportError as e:errors.append(str(e))
with tempfile.TemporaryDirectory() as d:
    if shutil.which('cc'):
        r=subprocess.run(['cc','-x','c','-','-lz','-o',d+'/z'],input='#include <zlib.h>\nint main(void){return zlibVersion()==0;}\n',text=True,capture_output=True)
        if r.returncode:errors.append('C zlib development headers/library unavailable: '+r.stderr)
report={'versions':versions,'errors':errors};print(json.dumps(report,indent=2));
if a.output:a.output.write_text(json.dumps(report,indent=2)+'\n')
sys.exit(bool(errors))
