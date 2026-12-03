#!/usr/bin/env python3
import subprocess,sys,time
start=time.monotonic(); result=subprocess.run(sys.argv[1:]); print(f'2K48 synthetic elapsed={time.monotonic()-start:.3f} s',flush=True);sys.exit(result.returncode)
