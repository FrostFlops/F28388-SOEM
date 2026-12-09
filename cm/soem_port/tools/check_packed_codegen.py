#!/usr/bin/env python3
"""Check how the TI Arm compiler accesses SOEM's packed structures.

Compiles cm/soem_port/test/codegen/packed_access.c with EXACTLY the
compiler command of the port's oshw.c in a finished build (taken from its
.cmd.json written by cm/build/build.py: same compiler, flags, defines,
include order, generated ec_options.h), keeps the assembly, and checks every
cg_* function:
  * no LDRD/STRD/LDM/STM/LDMIA/STMIA/LDMDB/STMDB/VLDR/VSTR on a base other
    than SP (these fault on unaligned addresses on Cortex-M4);
  * reports which load/store instructions each function uses.
Also runs a second variant with -O off (--opt_level=off).

Usage: python -I check_packed_codegen.py [--target ecat_cm_slaveinfo] [--config CM_FLASH]
Exit 0 = all functions OK. Writes out/<target>/<config>/codegen/.
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parent
CM = PORT.parent

BAD = re.compile(r'^\s*(LDRD|STRD|LDM\w*|STM\w*|VLDR|VSTR|VLDM\w*|VSTM\w*)\b\s*(.*)$', re.I)
LDST = re.compile(r'^\s*(LDR\w*|STR\w*|LDM\w*|STM\w*|PUSH|POP|BL|B\.W|BLX)\b', re.I)


def compile_variant(base_cmd, outdir, opt):
    outdir.mkdir(parents=True, exist_ok=True)
    src = PORT / 'test' / 'codegen' / 'packed_access.c'
    cmd = []
    for a in base_cmd:
        if a.startswith('--output_file=') or a.startswith('--preproc_dependency=') or \
                a == '--preproc_with_compile' or a == '-c':
            continue
        if a.startswith('--opt_level='):
            a = '--opt_level=%s' % opt
        if a.endswith('.c') and Path(a).name == 'oshw.c':
            continue
        cmd.append(a)
    cmd += ['--keep_asm', '--asm_directory=%s' % outdir, '--output_file=%s' % (outdir / 'packed_access.obj'),
            '-c', str(src)]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = p.stdout.decode('utf-8', 'replace')
    if p.returncode != 0:
        print(text)
        raise SystemExit('compile failed (opt %s)' % opt)
    return outdir / 'packed_access.asm', text


def analyse(asm):
    funcs, cur = {}, None
    for line in asm.read_text(encoding='utf-8', errors='replace').splitlines():
        m = re.match(r'^\|?(cg_\w+)\|?:\s*$', line) or re.match(r'^(cg_\w+):', line)
        if m:
            cur = m.group(1)
            funcs[cur] = {'insns': [], 'bad': []}
            continue
        if cur is None:
            continue
        s = line.split(';')[0]
        if re.match(r'^\s*\.(sect|global|clink|thumbfunc|align)', s) and funcs[cur]['insns']:
            pass
        mb = BAD.match(s)
        if mb:
            ops = mb.group(2)
            # stack-relative multi-word accesses are always aligned
            if re.search(r'\bSP\b', ops, re.I) and not mb.group(1).upper().startswith(('VLDR', 'VSTR')):
                pass
            else:
                funcs[cur]['bad'].append(s.strip())
        ml = LDST.match(s)
        if ml:
            funcs[cur]['insns'].append(ml.group(1).upper())
    return funcs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--target', default='ecat_cm_slaveinfo')
    ap.add_argument('--config', default='CM_FLASH')
    a = ap.parse_args()
    out = CM / 'out' / a.target / a.config
    sig = out / 'obj' / 'soem_port' / 'oshw__f2838x_cm__oshw.cmd.json'
    if not sig.exists():
        raise SystemExit('%s missing: build %s first (cm/build/build.py)' % (sig, a.target))
    base = json.loads(sig.read_text(encoding='utf-8'))
    ok = True
    for opt in ('2', 'off'):
        asm, diag = compile_variant(base, out / 'codegen' / ('O' + opt), opt)
        funcs = analyse(asm)
        if not funcs:
            raise SystemExit('no cg_* functions found in %s' % asm)
        print('--opt_level=%s  (%s)' % (opt, asm))
        for name in sorted(funcs):
            f = funcs[name]
            kinds = sorted(set(f['insns']))
            print('  %-24s %-4s %s' % (name, 'BAD' if f['bad'] else 'ok', ' '.join(kinds)))
            for b in f['bad']:
                print('      ' + b)
            ok = ok and not f['bad']
        if diag.strip():
            print('  compiler output:\n' + '\n'.join('    ' + l for l in diag.strip().splitlines()))
    print('RESULT: %s' % ('OK - no multi-word access on packed members' if ok else 'FAIL'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
