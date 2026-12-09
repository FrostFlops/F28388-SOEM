#!/usr/bin/env python3
"""Standalone command-line build for the F28388D EtherCAT-master images
(CPU1 companion + CM image), without CCS, without a CCS workspace and
without c2k.py. Invokes the TI compilers directly, one file at a time
(no parallel jobs).

  python build.py                     # all default targets, all their configs
  python build.py ecat_cm_probe --config CM_FLASH
  python build.py --list              # targets, groups, files, include order
  python build.py --rebuild           # ignore up-to-date checks
  python build.py --clean             # delete out/<target>/<config>
  python build.py soem_layout_check   # compile-only demo of the SOEM layout

Outputs (out-of-tree): E:/C2000/ecat_master/cm/out/<target>/<config>/
  obj/<group>/<file>.obj (+ .d dependency, .cmd.json command signature,
                          .diag.json compiler output + diagnostic counts)
  gen/                     generated headers
  <target>.out .map _linkInfo.xml   build.log   build_manifest.json
  .link.cmd.json .link.diag.json    link signature / linker output
  ../.project ../.cproject  c2k descriptor stub (see README.md)

Diagnostics of objects (and of the link) that are up to date are taken from
their .diag.json, so the warning counts, --strict and build_manifest.json
describe the whole image, not only what this run recompiled. The manifest
says how much was really compiled ('compiled', 'reused', 'object_status',
'link_fresh'). With --strict, an own object with warnings gets no signature,
so it is recompiled (and reported) on every run until the warning is gone.

--config only selects among a target's own 'configs' (targets.py).

Exit code 0 if everything built (and every post-link check passed), else 1.
Standard library only.
"""
import argparse
import fnmatch
import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
CM_ROOT = HERE.parent
ECAT_ROOT = CM_ROOT.parent
OUT_ROOT = CM_ROOT / 'out'

sys.path.insert(0, str(HERE))
import targets as T  # noqa: E402

DIAG_RE = re.compile(r'\b(warning|error|remark|fatal error)\b\s*#?(\d+)?(-D)?', re.I)


def fwd(p):
    return str(p).replace('\\', '/')


def env_paths(args):
    return {
        'CM': fwd(CM_ROOT),
        'ECAT': fwd(ECAT_ROOT),
        'SOEM': fwd(ECAT_ROOT / 'third_party' / 'SOEM'),
        'C2000WARE': fwd(os.environ.get('C2000WARE_ROOT', 'C:/ti/C2000Ware_26_02_00_00')),
        'CGT_ARM': fwd(os.environ.get('CGT_ARM', 'C:/ti/ti-cgt-arm_20.2.7.LTS')),
        'CGT_C2000': fwd(os.environ.get('CGT_C2000',
                                        'D:/ccs21/ccs/tools/compiler/ti-cgt-c2000_25.11.1.LTS')),
        'PYTHON': fwd(sys.executable),
        'DRIVERLIB': args.driverlib,
    }


def expand(s, ctx):
    try:
        return s.format(**ctx)
    except KeyError as e:
        raise SystemExit('unknown placeholder %s in %r' % (e, s))


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 16), b''):
            h.update(chunk)
    return h.hexdigest()


class Log:
    def __init__(self, path, verbose):
        self.f = open(path, 'w', encoding='utf-8', newline='\n')
        self.verbose = verbose

    def line(self, text, console=True):
        self.f.write(text + '\n')
        self.f.flush()
        if console:
            print(text, flush=True)

    def close(self):
        self.f.close()


def count_diags(text):
    n = {'warning': 0, 'error': 0, 'remark': 0}
    for m in DIAG_RE.finditer(text):
        kind = m.group(1).lower()
        if kind == 'fatal error':
            kind = 'error'
        # only count TI-style diagnostics ("warning #225-D:" / "error #20:" /
        # '"file", line N: warning:' / "warning:")
        tail = text[m.end():m.end() + 2]
        if m.group(2) or tail.startswith(':'):
            n[kind] += 1
    return n


def load_diag(path):
    """{'counts': {...}, 'output': str} saved next to an object / the link
    output, or None if missing or unreadable (the caller then rebuilds)."""
    try:
        d = json.loads(Path(path).read_text(encoding='utf-8'))
        counts = {k: int(d['counts'][k]) for k in ('warning', 'error', 'remark')}
        return {'counts': counts, 'output': str(d.get('output', ''))}
    except (OSError, ValueError, KeyError, TypeError):
        return None


def save_diag(path, counts, output):
    Path(path).write_text(json.dumps({'counts': counts, 'output': output}), encoding='utf-8')


def add_diag(result, counts, own):
    for k in counts:
        result['diagnostics'][k] += counts[k]
    if own:
        result['own_warnings'] += counts['warning']


def run(cmd, cwd=None):
    t0 = time.time()
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = p.stdout.decode('utf-8', errors='replace').replace('\r\n', '\n')
    return p.returncode, out, time.time() - t0


def tool_version(cc):
    try:
        rc, out, _ = run([cc, '-version'])
        first = [l.strip() for l in out.splitlines() if l.strip()]
        return first[0] if first else 'unknown'
    except OSError as e:
        return 'ERROR: %s' % e


# --------------------------------------------------------------------------
def resolve_groups(tgt, ctx):
    """[(group dict, [(src Path, obj relative name)])]"""
    result = []
    for g in tgt['groups']:
        root = Path(expand(g['root'], ctx))
        files = []
        for pat in g['files']:
            hits = sorted(glob.glob(str(root / expand(pat, ctx))))
            if not hits:
                raise SystemExit('group %s: pattern %s matched nothing under %s'
                                 % (g['name'], pat, fwd(root)))
            for h in hits:
                rel = fwd(Path(h).resolve().relative_to(root.resolve()))
                if any(fnmatch.fnmatch(rel, expand(x, ctx)) for x in g.get('exclude', [])):
                    continue
                if Path(h) not in [f for f, _ in files]:
                    files.append((Path(h), rel))
        objnames = {}
        out = []
        for src, rel in files:
            stem = Path(rel).with_suffix('').as_posix().replace('/', '__')
            if stem in objnames:
                raise SystemExit('group %s: two sources map to object %s' % (g['name'], stem))
            objnames[stem] = src
            out.append((src, stem + '.obj'))
        result.append((g, out))
    return result


def include_order(prof, tgt, g, ctx, gen_dir):
    inc = [expand(i, ctx) for i in g.get('includes', [])]
    inc.append(fwd(gen_dir))
    inc += [expand(i, ctx) for i in tgt.get('includes', [])]
    inc += [expand(i, ctx) for i in prof['platform_includes']]
    inc.append(expand(prof['cgt_root'], ctx) + '/include')
    return inc


def parse_deps(dfile, src):
    """TI --preproc_dependency output: one 'target: dependency' per line."""
    deps = [str(src)]
    try:
        for line in Path(dfile).read_text(encoding='utf-8', errors='replace').splitlines():
            if ': ' in line:
                dep = line.split(': ', 1)[1].strip().strip('"')
                if dep:
                    deps.append(dep)
    except OSError:
        return None
    return deps


def up_to_date(obj, sig_file, cmd, deps):
    if not obj.exists() or deps is None:
        return False
    try:
        if json.loads(sig_file.read_text(encoding='utf-8')) != cmd:
            return False
    except (OSError, ValueError):
        return False
    t = obj.stat().st_mtime
    for d in deps:
        try:
            if Path(d).stat().st_mtime > t:
                return False
        except OSError:
            return False
    return True


# --------------------------------------------------------------------------
def gen_builtin(name, tgt_name, config, prof, ctx, gen_dir, cc_version):
    if name == 'build_info':
        c2kw = Path(ctx['C2000WARE']).name.replace('C2000Ware_', '').replace('_', '.')
        text = ('/* generated by cm/build/build.py -- do not edit */\n'
                '#ifndef ECAT_BUILD_INFO_H\n#define ECAT_BUILD_INFO_H\n'
                '#define ECAT_BUILD_TARGET    "%s"\n'
                '#define ECAT_BUILD_CONFIG    "%s"\n'
                '#define ECAT_BUILD_TOOLCHAIN "%s"\n'
                '#define ECAT_BUILD_C2000WARE "%s"\n'
                '#define ECAT_BUILD_DRIVERLIB "%s"\n'
                '#endif\n' % (tgt_name, config, cc_version.replace('"', "'"), c2kw,
                              ctx['DRIVERLIB']))
        out = gen_dir / 'ecat_build_info.h'
        if not out.exists() or out.read_text(encoding='utf-8') != text:
            out.write_text(text, encoding='utf-8', newline='\n')
            return 'written'
        return 'unchanged'
    raise SystemExit('unknown builtin generator %r' % name)


def run_gen(step, tgt_name, config, prof, ctx, gen_dir, log, rebuild, cc_version):
    outputs = [gen_dir / o for o in step.get('outputs', [])]
    for o in outputs:
        o.parent.mkdir(parents=True, exist_ok=True)
    if 'builtin' in step:
        state = gen_builtin(step['builtin'], tgt_name, config, prof, ctx, gen_dir, cc_version)
        log.line('  gen  %-12s builtin %s -> %s' % (step['name'], step['builtin'], state))
        return True
    cmd = [expand(a, ctx) for a in step['cmd']]
    sig = gen_dir / ('.%s.cmd.json' % step['name'])
    inputs = [Path(expand(i, ctx)) for i in step.get('inputs', [])]
    # 'always': run on every build (the step itself keeps its outputs'
    # timestamps when nothing changed, e.g. gen_ec_options.py, which also
    # re-checks that the upstream checkout is pristine and pinned)
    fresh = (not rebuild and not step.get('always') and outputs and
             all(o.exists() for o in outputs) and sig.exists())
    if fresh:
        try:
            fresh = json.loads(sig.read_text(encoding='utf-8')) == cmd
        except ValueError:
            fresh = False
    if fresh:
        oldest = min(o.stat().st_mtime for o in outputs)
        fresh = all(i.exists() and i.stat().st_mtime <= oldest for i in inputs)
    if fresh:
        log.line('  gen  %-12s up to date' % step['name'])
        return True
    rc, out, dt = run(cmd)
    if out.strip():
        log.line(out.rstrip())
    missing = [fwd(o) for o in outputs if not o.exists()]
    if rc != 0 or missing:
        log.line('  gen  %-12s FAILED (exit %d, missing %s)' % (step['name'], rc, missing))
        return False
    sig.write_text(json.dumps(cmd), encoding='utf-8')
    log.line('  gen  %-12s ok (%.1f s)' % (step['name'], dt))
    return True


# --------------------------------------------------------------------------
MEM_RE = re.compile(r'^\s+(\S+)\s+([0-9a-fA-F]{8})\s+([0-9a-fA-F]{8,9})\s+([0-9a-fA-F]{8})'
                    r'\s+([0-9a-fA-F]{8})\s+(\S+)')
SYM_RE = re.compile(r'^(?:\d+\s+)?([0-9a-fA-F]{8})\s+(\S+)\s*$')


def parse_map(map_path):
    mem, syms, section = [], {}, None
    for line in Path(map_path).read_text(encoding='utf-8', errors='replace').splitlines():
        if line.startswith('MEMORY CONFIGURATION'):
            section = 'mem'
            continue
        if line.startswith('GLOBAL SYMBOLS: SORTED ALPHABETICALLY'):
            section = 'sym'
            continue
        if line.startswith('SEGMENT ALLOCATION') or line.startswith('SECTION ALLOCATION') or \
                line.startswith('GLOBAL SYMBOLS: SORTED BY'):
            section = None
            continue
        if section == 'mem':
            m = MEM_RE.match(line)
            if m:
                mem.append({'name': m.group(1), 'origin': int(m.group(2), 16),
                            'length': int(m.group(3), 16), 'used': int(m.group(4), 16)})
        elif section == 'sym':
            m = SYM_RE.match(line)
            if m:
                syms[m.group(2)] = int(m.group(1), 16)
    return mem, syms


def write_c2k_stub(tgt_name, tgt, prof):
    """Minimal .project/.cproject so that c2k.py's project resolver
    (read_project(): <name> from .project, DEVICE_CONFIGURATION_ID and
    <configuration name=...> from .cproject; out file = <dir>/<config>/<name>.out)
    can address out/<target>/ as a multi-core flash/run target. Not a CCS
    project: never import it into CCS and never 'c2k build' it."""
    d = OUT_ROOT / tgt_name
    d.mkdir(parents=True, exist_ok=True)
    (d / '.project').write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!-- c2k descriptor stub generated by ecat_master/cm/build/build.py; NOT a CCS project -->\n'
        '<projectDescription>\n\t<name>%s</name>\n\t<comment>generated stub, do not import</comment>\n'
        '</projectDescription>\n' % tgt_name, encoding='utf-8', newline='\n')
    # only the configurations this target is built in (an unsupported one
    # listed here would make "c2k ... --config X" look for a missing .out)
    confs = ''.join('\t\t<configuration name="%s" buildProperties="DEVICE_CONFIGURATION_ID=%s"/>\n'
                    % (c, prof['c2k_device_id']) for c in tgt['configs'])
    (d / '.cproject').write_text(
        '<?xml version="1.0" encoding="UTF-8" standalone="no"?>\n'
        '<!-- c2k descriptor stub generated by ecat_master/cm/build/build.py. NOT a CCS project:\n'
        '     do not import it and do not run "c2k build" on it. It only lets\n'
        '     "c2k flash|verify|run <this folder> ... --any-out" find <config>/%s.out\n'
        '     and derive the core from the configuration name. -->\n'
        '<cproject>\n\t<storageModule moduleId="ecat_master_stub">\n%s\t</storageModule>\n</cproject>\n'
        % (tgt_name, confs), encoding='utf-8', newline='\n')


# --------------------------------------------------------------------------
def build_one(tgt_name, config, args, ctx_base):
    tgt = T.TARGETS[tgt_name]
    prof = T.PROFILES[tgt['profile']]
    if config not in prof['configs']:
        raise SystemExit('%s: unknown configuration %s (have %s)'
                         % (tgt_name, config, list(prof['configs'])))
    pconf = prof['configs'][config]
    kind = tgt.get('kind', 'image')
    out_dir = OUT_ROOT / tgt_name / config
    obj_dir = out_dir / 'obj'
    gen_dir = out_dir / 'gen'
    ctx = dict(ctx_base, TARGET=tgt_name, CONFIG=config, OUT=fwd(out_dir), GEN=fwd(gen_dir))
    if args.clean:
        if out_dir.exists():
            shutil.rmtree(out_dir)
        print('cleaned %s' % fwd(out_dir))
        return {'target': tgt_name, 'config': config, 'ok': True, 'cleaned': True}
    obj_dir.mkdir(parents=True, exist_ok=True)
    gen_dir.mkdir(parents=True, exist_ok=True)
    log = Log(out_dir / 'build.log', args.verbose)
    cc = expand(prof['cc'], ctx)
    if not Path(cc).exists():
        raise SystemExit('compiler not found: %s' % cc)
    cc_version = tool_version(cc)
    result = {'target': tgt_name, 'config': config, 'kind': kind, 'ok': False,
              'compiler': cc_version, 'diagnostics': {'warning': 0, 'error': 0, 'remark': 0},
              'own_warnings': 0, 'compiled': 0, 'reused': 0, 'object_status': {},
              'objects': [], 'inputs': {}}
    log.line('=== %s [%s] %s' % (tgt_name, config, tgt.get('title', '')))
    log.line('  compiler: %s (%s)' % (fwd(cc), cc_version))

    ok = True
    for step in tgt.get('gen', []):
        ok = run_gen(step, tgt_name, config, prof, ctx, gen_dir, log, args.rebuild, cc_version) and ok
        # 'record': a JSON file written by the step (relative to {GEN}),
        # copied into build_manifest.json (e.g. the effective SOEM options)
        if ok and step.get('record'):
            try:
                result.setdefault('gen', {})[step['name']] = json.loads(
                    (gen_dir / step['record']).read_text(encoding='utf-8'))
            except (OSError, ValueError) as e:
                log.line('  gen  %-12s record %s unreadable: %s' % (step['name'], step['record'], e))
                ok = False
    if not ok:
        log.close()
        return result

    defines = list(prof['defines']) + list(pconf['defines']) + list(tgt.get('defines', [])) + \
        list(args.define or [])
    # optimisation: --opt on the command line > group 'opt' > target 'opt' > profile
    opt = ('--opt_level=%s' % args.opt) if args.opt else tgt.get('opt', prof['opt'])
    objs = []
    for g, files in resolve_groups(tgt, ctx):
        gdir = obj_dir / g['name']
        gdir.mkdir(parents=True, exist_ok=True)
        inc = include_order(prof, tgt, g, ctx, gen_dir)
        gdefs = defines + list(g.get('defines', []))
        gopt = opt if args.opt else g.get('opt', opt)
        for src, objname in files:
            obj = gdir / objname
            dfile = obj.with_suffix('.d')
            cmd = [cc] + prof['arch'] + [gopt] + prof['flags'] + list(g.get('cflags', [])) + \
                ['--define=%s' % d for d in gdefs] + ['--include_path=%s' % i for i in inc] + \
                ['--preproc_with_compile', '--preproc_dependency=%s' % fwd(dfile),
                 '--output_file=%s' % fwd(obj), '-c', fwd(src)]
            sig = obj.with_suffix('.cmd.json')
            diag_file = obj.with_suffix('.diag.json')
            own = not g.get('third_party')
            deps = parse_deps(dfile, src) if src.suffix.lower() in ('.c', '.cpp') else [str(src)]
            objs.append(obj)
            result['objects'].append(fwd(obj))
            if g.get('third_party'):
                result['inputs'][fwd(src)] = sha256(src)
            if not args.rebuild and up_to_date(obj, sig, cmd, deps):
                cached = load_diag(diag_file)
                if cached is not None:
                    # count what this object's compile reported back then
                    add_diag(result, cached['counts'], own)
                    result['reused'] += 1
                    result['object_status'][fwd(obj)] = 'reused'
                    if cached['output'].strip():
                        cw = cached['counts']['warning']
                        log.line('  cc   %-10s %-28s up to date%s, cached compiler output:' % (
                            g['name'], src.name,
                            (' (%d warning%s)' % (cw, '' if cw == 1 else 's')) if cw else ''))
                        log.line('\n'.join('       | (cached) ' + l
                                           for l in cached['output'].rstrip().splitlines()))
                    elif args.verbose:
                        log.line('  cc   %-10s %s (up to date)' % (g['name'], src.name))
                    continue
            for stale in (obj, diag_file):
                if stale.exists():
                    stale.unlink()
            rc, out, dt = run(cmd, cwd=str(gdir))
            d = count_diags(out)
            add_diag(result, d, own)
            result['compiled'] += 1
            result['object_status'][fwd(obj)] = 'compiled'
            log.line('  cc   %-10s %-28s %s%.1fs%s' % (
                g['name'], src.name, 'FAIL ' if rc != 0 or not obj.exists() else '',
                dt, (' (%d warning%s)' % (d['warning'], '' if d['warning'] == 1 else 's'))
                if d['warning'] else ''))
            if args.verbose:
                log.line('       ' + subprocess.list2cmdline(cmd))
            if out.strip():
                log.line('\n'.join('       | ' + l for l in out.rstrip().splitlines()))
            if rc != 0 or not obj.exists():
                ok = False
                log.line('       command: ' + subprocess.list2cmdline(cmd), console=True)
                break
            # diagnostics first, then the signature that makes the object
            # "up to date": a reused object always has its diagnostics
            save_diag(diag_file, d, out)
            if args.strict and own and d['warning']:
                # no signature: recompiled and reported again next time
                if sig.exists():
                    sig.unlink()
            else:
                sig.write_text(json.dumps(cmd), encoding='utf-8')
        if not ok:
            break

    if ok and kind == 'image':
        ok = link(tgt_name, tgt, prof, pconf, config, ctx, out_dir, objs, opt, defines, log,
                  result, args)
    if ok and args.strict and result['own_warnings']:
        log.line('  --strict: %d warning(s) in our own sources' % result['own_warnings'])
        ok = False
    result['ok'] = ok
    (out_dir / 'build_manifest.json').write_text(json.dumps(result, indent=1), encoding='utf-8')
    log.line('  => %s' % ('OK' if ok else 'FAILED'))
    log.close()
    return result


def link(tgt_name, tgt, prof, pconf, config, ctx, out_dir, objs, opt, defines, log, result, args):
    out = out_dir / ('%s.out' % tgt_name)
    map_ = out_dir / ('%s.map' % tgt_name)
    xml = out_dir / ('%s_linkInfo.xml' % tgt_name)
    main_cmd = pconf['cmd'] if args.stock_cmd else tgt.get('cmd_override', {}).get(config, pconf['cmd'])
    cmd_files = [expand(main_cmd, ctx)] + [expand(c, ctx) for c in tgt.get('link_cmds', [])]
    result['linker_cmd_files'] = [fwd(c) for c in cmd_files]
    log.line('  link cmd: %s' % ', '.join(Path(c).name for c in cmd_files))
    libs = [expand(l, ctx) for l in prof['libs']]
    for f in cmd_files + [l for l in libs if not l.startswith('-')]:
        if not Path(f).exists():
            log.line('  link: missing %s' % f)
            return False
        result['inputs'][fwd(f)] = sha256(f)
    cc = expand(prof['cc'], ctx)
    cmd = [cc] + prof['arch'] + [opt] + prof['flags'] + \
        ['-z', '-m%s' % fwd(map_), '--xml_link_info=%s' % fwd(xml),
         '--stack_size=%s' % tgt.get('stack_size', prof['stack_size']),
         '--heap_size=%s' % tgt.get('heap_size', prof['heap_size'])] + \
        [expand(x, ctx) for x in prof['lflags']] + list(pconf['lflags']) + \
        ['-o', fwd(out)] + [fwd(o) for o in objs] + cmd_files + libs
    sig = out_dir / '.link.cmd.json'
    diag_file = out_dir / '.link.diag.json'
    deps = [str(o) for o in objs] + cmd_files + [l for l in libs if not l.startswith('-')]
    cached = None
    if not args.rebuild and up_to_date(out, sig, cmd, deps) and map_.exists():
        cached = load_diag(diag_file)
    if cached is not None:
        add_diag(result, cached['counts'], True)
        result['link_fresh'] = False
        cw = cached['counts']['warning']
        log.line('  link %s (up to date%s)' % (out.name, (', %d cached warning%s' % (
            cw, '' if cw == 1 else 's')) if cw else ''))
        if sum(cached['counts'].values()) and cached['output'].strip():
            log.line('\n'.join('       | (cached) ' + l for l in cached['output'].rstrip().splitlines()))
    else:
        for stale in (out, diag_file):
            if stale.exists():
                stale.unlink()
        rc, text, dt = run(cmd, cwd=str(out_dir))
        d = count_diags(text)
        add_diag(result, d, True)
        result['link_fresh'] = True
        log.line('  link %-33s %s%.1fs%s' % (out.name, 'FAIL ' if rc != 0 or not out.exists() else '',
                                             dt, (' (%d warnings)' % d['warning']) if d['warning'] else ''))
        if args.verbose:
            log.line('       ' + subprocess.list2cmdline(cmd))
        if text.strip():
            log.line('\n'.join('       | ' + l for l in text.rstrip().splitlines()))
        if rc != 0 or not out.exists():
            log.line('       command: ' + subprocess.list2cmdline(cmd))
            return False
        save_diag(diag_file, d, text)
        if args.strict and d['warning']:
            if sig.exists():
                sig.unlink()
        else:
            sig.write_text(json.dumps(cmd), encoding='utf-8')
    result['out'] = fwd(out)
    result['out_sha256'] = sha256(out)
    result['map'] = fwd(map_)
    mem, syms = parse_map(map_)
    unit = prof['size_unit']
    result['memory'] = {'unit': unit, 'regions': mem}
    log.line('  memory (%s): region used/length' % unit)
    for r in mem:
        if r['used']:
            log.line('     %-18s 0x%08X  %7d / %-7d (%3.0f%%)' % (
                r['name'], r['origin'], r['used'], r['length'], 100.0 * r['used'] / r['length']))
    checks_ok = True
    result['symbol_checks'] = {}
    for sym, want in sorted(tgt.get('symbol_checks', {}).items()):
        got = syms.get(sym)
        good = got == want
        checks_ok = checks_ok and good
        result['symbol_checks'][sym] = {'expected': '0x%08X' % want,
                                        'actual': None if got is None else '0x%08X' % got,
                                        'ok': good}
        log.line('  check %-22s expected 0x%08X got %s -> %s' % (
            sym, want, 'missing' if got is None else '0x%08X' % got, 'ok' if good else 'MISMATCH'))
    # symbol_ranges: {config: {symbol: (lo, hi)}}, lo <= address < hi
    for sym, (lo, hi) in sorted(tgt.get('symbol_ranges', {}).get(config, {}).items()):
        got = syms.get(sym)
        good = got is not None and lo <= got < hi
        checks_ok = checks_ok and good
        result['symbol_checks'][sym] = {'expected': '0x%08X..0x%08X' % (lo, hi - 1),
                                        'actual': None if got is None else '0x%08X' % got,
                                        'ok': good}
        log.line('  check %-22s in 0x%08X..0x%08X got %s -> %s' % (
            sym, lo, hi - 1, 'missing' if got is None else '0x%08X' % got,
            'ok' if good else 'OUT OF RANGE'))
    if not args.no_c2k_shim:
        write_c2k_stub(tgt_name, tgt, prof)
    return checks_ok


# --------------------------------------------------------------------------
def list_targets(ctx_base):
    for name, tgt in T.TARGETS.items():
        prof = T.PROFILES[tgt['profile']]
        print('%s%s  [%s, %s] configs=%s' % (name, '' if tgt.get('default', True) else ' (not default)',
                                              tgt['profile'], tgt.get('kind', 'image'), tgt['configs']))
        print('   %s' % tgt.get('title', ''))
        ctx = dict(ctx_base, TARGET=name, CONFIG=tgt['configs'][0],
                   OUT=fwd(OUT_ROOT / name / tgt['configs'][0]),
                   GEN=fwd(OUT_ROOT / name / tgt['configs'][0] / 'gen'))
        for g, files in resolve_groups(tgt, ctx):
            print('   group %-14s %s' % (g['name'], ', '.join(fwd(f) for f, _ in files)))
            for i, inc in enumerate(include_order(prof, tgt, g, ctx, Path(ctx['GEN'])), 1):
                print('        -I%d %s' % (i, inc))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('targets', nargs='*', help='targets (default: every target with default=True)')
    ap.add_argument('--config', action='append',
                    help="configuration(s), default: all of the target's 'configs'; targets that "
                         "do not have it are skipped (an error if the target was named)")
    ap.add_argument('--rebuild', action='store_true', help='ignore up-to-date checks')
    ap.add_argument('--clean', action='store_true', help='delete the output folders')
    ap.add_argument('--list', action='store_true', help='show targets, sources, include order')
    ap.add_argument('--verbose', '-v', action='store_true', help='print full command lines')
    ap.add_argument('--opt', help='override the optimisation level (off, 0..4)')
    ap.add_argument('--define', '-D', action='append', help='extra define for every source')
    ap.add_argument('--driverlib', choices=['Debug', 'Release'], default='Debug',
                    help='prebuilt driverlib variant (C2000Ware projects link Debug)')
    ap.add_argument('--strict', action='store_true',
                    help='fail on warnings in our own sources (not C2000Ware/SOEM)')
    ap.add_argument('--no-c2k-shim', action='store_true', help='do not write out/<target>/.project/.cproject')
    ap.add_argument('--stock-cmd', action='store_true',
                    help="link with the profile's C2000Ware .cmd, ignoring the target's cmd_override")
    args = ap.parse_args()

    ctx_base = env_paths(args)
    for key in ('C2000WARE', 'CGT_ARM', 'CGT_C2000'):
        if not Path(ctx_base[key]).is_dir():
            print('warning: %s directory not found: %s' % (key, ctx_base[key]))
    if args.list:
        list_targets(ctx_base)
        return 0
    names = args.targets or [n for n, t in T.TARGETS.items() if t.get('default', True)]
    for n in names:
        if n not in T.TARGETS:
            raise SystemExit('unknown target %s (have %s)' % (n, list(T.TARGETS)))
    results = []
    skipped = []
    for n in names:
        tconfs = T.TARGETS[n]['configs']
        if args.config:
            missing = [c for c in args.config if c not in tconfs]
            if missing and args.targets:
                raise SystemExit('%s: no configuration %s (target has %s)'
                                 % (n, ', '.join(missing), tconfs))
            if missing:
                skipped.append('%s (has %s)' % (n, ', '.join(tconfs)))
    t0 = time.time()
    for n in names:
        tconfs = T.TARGETS[n]['configs']
        configs = [c for c in args.config if c in tconfs] if args.config else tconfs
        for c in configs:
            results.append(build_one(n, c, args, ctx_base))
    print('\n=== summary (%.1f s)' % (time.time() - t0))
    for r in results:
        if r.get('cleaned'):
            continue
        d = r['diagnostics']
        print('  %-18s %-10s %-6s warnings=%d errors=%d compiled=%d reused=%d%s' % (
            r['target'], r['config'], 'OK' if r['ok'] else 'FAILED', d['warning'], d['error'],
            r.get('compiled', 0), r.get('reused', 0),
            ('  ' + r['out']) if r.get('out') else ''))
    for s_ in skipped:
        print('  skipped (no such configuration): %s' % s_)
    if not results:
        print('nothing built')
        return 1
    return 0 if all(r['ok'] for r in results) else 1


if __name__ == '__main__':
    sys.exit(main())
