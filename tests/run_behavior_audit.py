#!/usr/bin/env python3
"""Build and run tests/behavior_audit.cpp against the current objects.

Run after `make`, from the project root (macOS arm64 / Homebrew Qt):
    python3 tests/run_behavior_audit.py [report.json]
"""
import os, re, subprocess, sys, tempfile
from pathlib import Path
s = Path('Makefile').read_text().replace('\\\n', ' ')
v = dict(re.findall(r'^(\w+)\s*=\s*(.*)$', s, re.M))
objects = v['OBJECTS'].split(); objects.remove('main.o')
tmp = Path(tempfile.gettempdir())
obj, exe = tmp / 'hornet-audit.o', tmp / 'hornet-audit'
cxx = [v['CXX']] + v['CXXFLAGS'].replace('$(EXPORT_ARCH_ARGS)', '-arch arm64').replace('$(DEFINES)', '').split()
subprocess.run(cxx + v['DEFINES'].split() + v['INCPATH'].split() + ['-c', os.environ.get('HORNET_AUDIT_SRC', 'tests/behavior_audit.cpp'), '-o', str(obj)], check=True)
flags = v['LFLAGS'].replace('$(EXPORT_ARCH_ARGS)', '-arch arm64').split()
libs = v['LIBS'].replace('$(SUBLIBS)', '').split()
subprocess.run([v['LINK']] + flags + ['-o', str(exe), str(obj)] + objects + libs, check=True)
report = sys.argv[1] if len(sys.argv) > 1 else str(tmp / 'hornet-audit.json')
# A 1920x1080 screen at 2x (Retina-like) so long moves have room and the
# HiDPI drawing path runs.  Override with HORNET_AUDIT_DPR=1.
cfg = tmp / 'hornet-audit-screen.json'
cfg.write_text('{"screens":[{"name":"audit","x":0,"y":0,"width":1920,"height":1080,'
               '"logicalDpi":96,"logicalBaseDpi":96,"dpr":%s}]}' % os.environ.get('HORNET_AUDIT_DPR', '2'))
cmd = [str(exe), report]
if os.environ.get('HORNET_AUDIT_LLDB'):
    cmd = ['lldb', '-b', '-o', 'run', '-o', 'bt 25', '--'] + cmd
r = subprocess.run(cmd, env={**os.environ, 'QT_QPA_PLATFORM': f'offscreen:configfile={cfg}'})
print('report:', report)
sys.exit(r.returncode)
