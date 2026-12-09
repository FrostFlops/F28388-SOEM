#!/usr/bin/env python3
"""Build the f2838x_cm port the way it would look INSIDE upstream SOEM,
with SOEM's own CMake, to check the upstream candidate files.

Never touches third_party/SOEM: it exports the pinned checkout with
"git archive" into a build-time copy, overlays the port
  soem_port/osal/f2838x_cm/*                -> osal/f2838x_cm/
  soem_port/oshw/f2838x_cm/{oshw,nicdrv}.*, oshw_mac.h -> oshw/f2838x_cm/
  soem_port/upstream_candidates/cmake/f2838x_cm.cmake  -> cmake/
(the EMAC glue oshw_mac_f2838x_emac.c is BSP code, not part of the library,
like the rt-kernel port), then runs

  cmake -G Ninja -C config/f2838x_cm_options.cmake
        -DCMAKE_TOOLCHAIN_FILE=upstream_candidates/cmake/toolchain-f2838x_cm-armcl.cmake
        -DC2000WARE_ROOT=... -DSOEM_BUILD_SAMPLES=OFF
  cmake --build <dir> --target soem -j 1

and compares the CMake-generated ec_options.h with the one the project
build generated (cm/out/<target>/CM_FLASH/gen/soem/ec_options.h).

Usage: python -I test_upstream_candidate.py [--target ecat_cm_slaveinfo]
Output: cm/out/upstream_candidate/ (src/, build/, test.log). Exit 0 = OK.
"""
import argparse
import io
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parent
CM = PORT.parent
SOEM = CM.parent / 'third_party' / 'SOEM'
OUT = CM / 'out' / 'upstream_candidate'


def run(cmd, log, cwd=None):
    log.write('$ %s\n' % subprocess.list2cmdline([str(c) for c in cmd]))
    p = subprocess.run([str(c) for c in cmd], cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = p.stdout.decode('utf-8', 'replace')
    log.write(text + '\n')
    log.flush()
    return p.returncode, text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--target', default='ecat_cm_slaveinfo')
    ap.add_argument('--cmake', default=shutil.which('cmake') or 'C:/Program Files/CMake/bin/cmake.exe')
    ap.add_argument('--c2000ware', default=os.environ.get('C2000WARE_ROOT', 'C:/ti/C2000Ware_26_02_00_00'))
    a = ap.parse_args()
    if not shutil.which('ninja'):
        raise SystemExit('ninja not found in PATH')
    if OUT.exists():
        shutil.rmtree(OUT)
    src, build = OUT / 'src', OUT / 'build'
    src.mkdir(parents=True)
    log = open(OUT / 'test.log', 'w', encoding='utf-8', newline='\n')

    # 1. pristine export of the pinned upstream commit (checkout untouched)
    p = subprocess.run(['git', '-C', str(SOEM), 'archive', '--format=tar', 'HEAD'],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if p.returncode:
        raise SystemExit('git archive failed: %s' % p.stderr.decode())
    with tarfile.open(fileobj=io.BytesIO(p.stdout)) as t:
        t.extractall(src, filter='data')
    head = subprocess.run(['git', '-C', str(SOEM), 'rev-parse', 'HEAD'], stdout=subprocess.PIPE).stdout.decode().strip()
    log.write('upstream export: %s\n' % head)

    # 2. overlay the port (what a contribution would add)
    (src / 'osal' / 'f2838x_cm').mkdir()
    (src / 'oshw' / 'f2838x_cm').mkdir()
    for f in ('osal.c', 'osal_defs.h'):
        shutil.copy2(PORT / 'osal' / 'f2838x_cm' / f, src / 'osal' / 'f2838x_cm' / f)
    for f in ('oshw.c', 'oshw.h', 'nicdrv.c', 'nicdrv.h', 'oshw_mac.h'):
        shutil.copy2(PORT / 'oshw' / 'f2838x_cm' / f, src / 'oshw' / 'f2838x_cm' / f)
    shutil.copy2(PORT / 'upstream_candidates' / 'cmake' / 'f2838x_cm.cmake', src / 'cmake' / 'f2838x_cm.cmake')

    # 3. configure + build the library with SOEM's own CMake
    rc, text = run([a.cmake, '-G', 'Ninja', '-S', src, '-B', build,
                    '-C', PORT / 'config' / 'f2838x_cm_options.cmake',
                    '-DCMAKE_TOOLCHAIN_FILE=%s' % (PORT / 'upstream_candidates' / 'cmake' /
                                                   'toolchain-f2838x_cm-armcl.cmake').as_posix(),
                    '-DC2000WARE_ROOT=%s' % a.c2000ware, '-DSOEM_BUILD_SAMPLES=OFF',
                    '-DCMAKE_BUILD_TYPE=Release'], log)
    print('configure: rc=%d' % rc)
    for ln in text.splitlines():
        if 'Building for' in ln or 'CMake Warning' in ln or 'CMake Error' in ln or 'compiler identification' in ln:
            print('  ' + ln.strip())
    if rc:
        print('see %s' % (OUT / 'test.log'))
        return 1
    rc, text = run([a.cmake, '--build', build, '--target', 'soem', '-j', '1'], log)
    warns = [ln for ln in text.splitlines() if 'warning' in ln.lower()]
    print('build soem: rc=%d, %d warning line(s)' % (rc, len(warns)))
    for w in warns:
        print('  ' + w.strip())
    libs = list(build.glob('**/*soem*.lib')) + list(build.glob('**/*soem*.a'))
    for l in libs:
        print('  library: %s (%d bytes)' % (l.relative_to(OUT), l.stat().st_size))
    if rc or not libs:
        print('see %s' % (OUT / 'test.log'))
        return 1

    # 4. same ec_options.h as the project build?
    mine = CM / 'out' / a.target / 'CM_FLASH' / 'gen' / 'soem' / 'ec_options.h'
    theirs = build / 'include' / 'soem' / 'ec_options.h'
    if mine.exists() and theirs.exists():
        same = mine.read_bytes().replace(b'\r\n', b'\n') == theirs.read_bytes().replace(b'\r\n', b'\n')
        print('ec_options.h: CMake configure_file %s project generator' % ('==' if same else '!='))
        if not same:
            return 1
    else:
        print('ec_options.h comparison skipped (%s missing)' % (mine if not mine.exists() else theirs))
    # 5. the export must not have touched the checkout
    st = subprocess.run(['git', '-C', str(SOEM), 'status', '--porcelain'], stdout=subprocess.PIPE).stdout.decode().strip()
    print('third_party/SOEM git status: %s' % ('clean' if not st else st))
    return 0 if not st else 1


if __name__ == '__main__':
    sys.exit(main())
