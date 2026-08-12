#!/usr/bin/env python3
"""Run ./code in a given dir on an input file; report wall time + max RSS."""
import subprocess, resource, sys, time, os

workdir, infile = sys.argv[1], sys.argv[2]
t0 = time.time()
with open(infile, 'rb') as fin, open(os.path.join(workdir, 'got.txt'), 'wb') as fout:
    p = subprocess.run(['./code'], stdin=fin, stdout=fout, cwd=workdir)
wall = time.time() - t0
ru = resource.getrusage(resource.RUSAGE_CHILDREN)
print(f"exit={p.returncode} wall={wall:.3f}s maxrss={ru.ru_maxrss} KB")
sys.exit(0 if p.returncode == 0 else 1)
