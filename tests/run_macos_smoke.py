#!/usr/bin/env python3
"""Run after make, from the project root (macOS arm64 / Homebrew Qt)."""
import os
import re,subprocess
from pathlib import Path
s=Path('Makefile').read_text().replace('\\\n',' ')
v=dict(re.findall(r'^(\w+)\s*=\s*(.*)$',s,re.M))
objects=v['OBJECTS'].split();objects.remove('main.o')
cmd=[v['CXX']]+v['CXXFLAGS'].replace('$(EXPORT_ARCH_ARGS)','-arch arm64').replace('$(DEFINES)','').split()+v['DEFINES'].split()+v['INCPATH'].split()+['-c','tests/runtime_smoke.cpp','-o','/tmp/hornet-smoke.o']
subprocess.run(cmd,check=True)
flags=v['LFLAGS'].replace('$(EXPORT_ARCH_ARGS)','-arch arm64').split()
libs=v['LIBS'].replace('$(SUBLIBS)','').split()
subprocess.run([v['LINK']]+flags+['-o','/tmp/hornet-smoke','/tmp/hornet-smoke.o']+objects+libs,check=True)

subprocess.run(['/tmp/hornet-smoke'], env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'}, check=True)
