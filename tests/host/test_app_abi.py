"""The QNX 6.3.2 GCC 3.3.5 of CFW and the free GCC of the apps agree on the SH4 calling convention.

Both compile tests/app/abi/side.c; qemu-sh4 runs every optimisation pair, and one wrong FPU mode that
must be noticed. Needs the QNX compiler and Docker: docker build -t cfw-app-test tests/app"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
QNX = Path(os.environ.get('QNX_HOST', 'C:/QNX630/host/win32/x86'))
GCC = QNX / 'usr/bin/ntosh-gcc-3.3.5.exe'
LIBGCC = QNX / 'usr/lib/gcc-lib/sh-unknown-nto-qnx6.3.0/3.3.5/libgcc.a'
IMAGE = 'cfw-app-test'
LEVELS = ('O0', 'Os', 'O2')
RUN = r'''set -e
F="-ml -ffreestanding -fPIC -std=gnu99 -fno-asynchronous-unwind-tables -fno-stack-protector -Wall -DPFX=f -I/src"
link() { sh4-linux-gnu-gcc -static -Wl,-z,muldefs /src/main.c "$1" "$2" /w/libgcc.a -o "$3" 2>/dev/null; }
for o in O0 Os O2; do sh4-linux-gnu-gcc -m4 $F -$o -c /src/side.c -o /w/f_$o.o; done
for q in O0 Os O2; do for f in O0 Os O2; do
  link /w/q_$q.o /w/f_$f.o /w/t; echo "PAIR $q $f $(qemu-sh4 /w/t | head -1)"; done; done
link /w/q_bad.o /w/f_Os.o /w/t; qemu-sh4 /w/t >/dev/null 2>&1 && echo BAD unnoticed || echo BAD noticed
'''


def ready():
    docker = shutil.which('docker')
    return GCC.is_file() and LIBGCC.is_file() and docker and \
        subprocess.run([docker, 'image', 'inspect', IMAGE], capture_output=True).returncode == 0


@unittest.skipUnless(ready(), 'needs the QNX compiler and the Docker image cfw-app-test')
class AbiTests(unittest.TestCase):
    def test_both_compilers_agree(self):
        env = dict(os.environ, QNX_HOST=str(QNX), QNX_TARGET=os.environ.get('QNX_TARGET', 'C:/QNX630/target/qnx6'))
        env['PATH'] = str(QNX / 'usr/bin') + os.pathsep + env['PATH']
        source = ROOT / 'tests/app/abi'
        with tempfile.TemporaryDirectory() as td:
            shutil.copyfile(LIBGCC, Path(td) / 'libgcc.a')
            for name, cpu, level in [(o, '-m4', o) for o in LEVELS] + [('bad', '-m4-single', 'Os')]:
                command = [str(GCC), cpu, '-ml', '-fPIC', '-std=gnu99', '-' + level, '-DPFX=q', '-c',
                           str(source / 'side.c'), '-o', str(Path(td) / ('q_%s.o' % name))]
                for _ in range(3):  # this old compiler sometimes fails to start under load
                    r = subprocess.run(command, env=env, capture_output=True, text=True)
                    if r.returncode == 0: break
                self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run(['docker', 'run', '--rm', '--network', 'none', '-v', '%s:/src:ro' % source,
                                '-v', '%s:/w' % td, IMAGE, 'sh', '-c', RUN], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        lines = r.stdout.splitlines()
        self.assertEqual(sum(line.startswith('PAIR') for line in lines), 9)
        self.assertEqual(lines[-1], 'BAD noticed')
        for line in lines[:-1]:
            faults = re.findall(r' ([0-9a-f]{5})(?![0-9a-f])', line)
            self.assertEqual(len(faults), 4, line)
            self.assertEqual(set(faults), {'00000'}, line)


if __name__ == '__main__':
    unittest.main()
