#!/usr/bin/env python3
"""Generate soem/ec_options.h for the F2838x CM port from the UNMODIFIED
upstream template, the way SOEM's own CMake does it.

Upstream SOEM v2 (CMakeLists.txt) declares every build option as
    set(EC_xxx <default> CACHE STRING "<doc>")      (and option(EC_DEBUG ...))
converts EC_PRIMARY_MAC / EC_SECONDARY_MAC with its convert_mac() macro and
runs configure_file(include/soem/ec_options.h.in .../soem/ec_options.h).

This script does the same without CMake on the build host:
  1. reads the defaults from <soem>/CMakeLists.txt (not copied: an upgrade
     brings its new defaults along),
  2. applies an initial-cache file (the same file works with "cmake -C"),
     with the same precedence: a value from the initial cache wins,
  3. converts the MAC addresses like convert_mac(),
  4. substitutes @VAR@ and ${VAR} in the template like configure_file()
     (without @ONLY), but FAILS on anything CMake would silently turn into
     an empty string (unknown variable, #cmakedefine, unknown option name
     in the initial cache, malformed MAC),
  5. writes the header (LF line endings, only if the content changed) and a
     JSON sidecar with the effective values, EC_DEBUG and the upstream git
     state.

It also checks that the upstream checkout is pristine (git status empty)
and at the pinned commit (--pin FILE), so a build can never silently use a
modified or different SOEM.

Usage:
  python -I gen_ec_options.py --soem DIR --options FILE --out HEADER
         [--json FILE] [--pin FILE] [--no-git-check] [-D NAME=VALUE ...]

Standard library only. Exit code 0 on success.
"""
import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path


# --------------------------------------------------------------------------
# A small reader for CMake command invocations: name(arg arg "quoted arg")
# Handles # comments, quoted arguments with \-escapes, unquoted arguments,
# commands spanning lines. Enough for CMakeLists.txt option declarations
# and initial-cache files; anything it cannot parse raises an error.
# --------------------------------------------------------------------------
class CMakeParseError(Exception):
    pass


def cmake_commands(text, path='<text>'):
    i, n, line = 0, len(text), 1
    out = []
    while i < n:
        c = text[i]
        if c == '\n':
            line += 1
            i += 1
            continue
        if c.isspace():
            i += 1
            continue
        if c == '#':
            if text.startswith('#[[', i) or re.match(r'#\[=*\[', text[i:i + 10]):
                m = re.match(r'#\[(=*)\[', text[i:])
                close = ']' + m.group(1) + ']'
                j = text.find(close, i)
                if j < 0:
                    raise CMakeParseError('%s:%d: unterminated bracket comment' % (path, line))
                line += text.count('\n', i, j)
                i = j + len(close)
                continue
            while i < n and text[i] != '\n':
                i += 1
            continue
        m = re.match(r'[A-Za-z_][A-Za-z0-9_]*', text[i:])
        if not m:
            raise CMakeParseError('%s:%d: unexpected %r' % (path, line, c))
        name = m.group(0)
        start_line = line
        i += len(name)
        while i < n and text[i] in ' \t':
            i += 1
        if i >= n or text[i] != '(':
            raise CMakeParseError('%s:%d: expected ( after %s' % (path, line, name))
        i += 1
        args, depth = [], 0
        while True:
            if i >= n:
                raise CMakeParseError('%s:%d: unterminated %s(' % (path, start_line, name))
            c = text[i]
            if c == '\n':
                line += 1
                i += 1
            elif c.isspace():
                i += 1
            elif c == '#':
                while i < n and text[i] != '\n':
                    i += 1
            elif c == ')' and depth == 0:
                i += 1
                break
            elif c == '"':
                i += 1
                buf = []
                while True:
                    if i >= n:
                        raise CMakeParseError('%s:%d: unterminated string' % (path, line))
                    c = text[i]
                    if c == '\\' and i + 1 < n:
                        e = text[i + 1]
                        buf.append({'n': '\n', 't': '\t', 'r': '\r', ';': '\\;'}.get(e, e))
                        i += 2
                        continue
                    if c == '"':
                        i += 1
                        break
                    if c == '\n':
                        line += 1
                    buf.append(c)
                    i += 1
                args.append(('q', ''.join(buf)))
            else:
                buf = []
                while i < n:
                    c = text[i]
                    if c.isspace() or c in '"#':
                        break
                    if c == '(':
                        depth += 1
                    elif c == ')':
                        if depth == 0:
                            break
                        depth -= 1
                    buf.append(c)
                    i += 1
                args.append(('u', ''.join(buf)))
        out.append((name.lower(), args, start_line))
    return out


def set_cache_value(args, where):
    """set(<var> <value>... CACHE <type> <doc> [FORCE]) -> (var, value, type)"""
    vals = [a[1] for a in args]
    if 'CACHE' not in vals:
        return None
    k = vals.index('CACHE')
    if k < 1 or k + 1 >= len(vals):
        raise CMakeParseError('%s: malformed set(... CACHE <type> ...)' % where)
    var = vals[0]
    value = ';'.join(vals[1:k])
    ctype = vals[k + 1]
    return var, value, ctype


def upstream_defaults(soem):
    path = Path(soem) / 'CMakeLists.txt'
    text = path.read_text(encoding='utf-8')
    defaults, options, mac_macro = {}, {}, False
    for name, args, line in cmake_commands(text, str(path)):
        where = '%s:%d' % (path, line)
        if name == 'set':
            r = set_cache_value(args, where)
            if r and r[0].startswith('EC_'):
                defaults[r[0]] = r[1]
        elif name == 'option' and args and args[0][1].startswith('EC_'):
            options[args[0][1]] = (args[2][1].upper() if len(args) > 2 else 'OFF')
        elif name == 'macro' and args and args[0][1] == 'convert_mac':
            mac_macro = True
    if not defaults:
        raise SystemExit('no set(EC_* ... CACHE ...) found in %s: upstream layout changed, '
                         'review cm/soem_port/UPSTREAM.md' % path)
    if not mac_macro:
        raise SystemExit('macro convert_mac() not found in %s: upstream changed how MAC '
                         'addresses reach ec_options.h; review this script' % path)
    return defaults, options


def initial_cache(path, known):
    text = Path(path).read_text(encoding='utf-8')
    vals = {}
    for name, args, line in cmake_commands(text, str(path)):
        where = '%s:%d' % (path, line)
        if name != 'set':
            raise SystemExit('%s: only set(... CACHE ...) is allowed in the options file, got %s()'
                             % (where, name))
        r = set_cache_value(args, where)
        if not r:
            raise SystemExit('%s: set() without CACHE has no effect in an initial-cache file' % where)
        var, value, _ = r
        if var not in known:
            raise SystemExit('%s: %s is not an option of this SOEM version (typo, or removed '
                             'upstream?)' % (where, var))
        vals[var] = value
    return vals


RE_BYTE = '([0-9A-Fa-f][0-9A-Fa-f])'
RE_MAC = re.compile('^' + ':'.join([RE_BYTE] * 6) + '$')


def convert_mac(address, var):
    """CMakeLists.txt macro convert_mac(): "aa:bb:cc:dd:ee:ff" ->
    "{0xaabb, 0xccdd, 0xeeff}" (CMake would pass a malformed address through
    unchanged and break the build later; fail here instead)."""
    m = RE_MAC.match(address)
    if not m:
        raise SystemExit('%s=%r is not a MAC address aa:bb:cc:dd:ee:ff' % (var, address))
    b = m.groups()
    return '{0x%s%s, 0x%s%s, 0x%s%s}' % b


def configure(template_text, variables):
    errors = []
    if re.search(r'^\s*#\s*cmakedefine', template_text, re.M):
        errors.append('#cmakedefine in the template (not handled by this script)')

    def at(m):
        k = m.group(1)
        if k not in variables:
            errors.append('@%s@ is not defined' % k)
            return m.group(0)
        return variables[k]

    def dollar(m):
        k = m.group(1)
        if k not in variables:
            errors.append('${%s} is not defined' % k)
            return m.group(0)
        return variables[k]

    out = re.sub(r'@([A-Za-z_][A-Za-z0-9_]*)@', at, template_text)
    out = re.sub(r'\$\{([A-Za-z_][A-Za-z0-9_]*)\}', dollar, out)
    if errors:
        raise SystemExit('template substitution failed:\n  ' + '\n  '.join(sorted(set(errors))))
    return out


def git(soem, *args):
    try:
        p = subprocess.run(['git', '-C', str(soem)] + list(args), stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE)
    except OSError as e:
        return None, str(e)
    return p.returncode, p.stdout.decode('utf-8', 'replace').strip()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--soem', required=True, help='pristine upstream SOEM checkout')
    ap.add_argument('--options', required=True, help='initial-cache file (cmake -C format)')
    ap.add_argument('--out', required=True, help='output header (.../soem/ec_options.h)')
    ap.add_argument('--json', help='sidecar with the effective values')
    ap.add_argument('--pin', help='file with the pinned upstream commit (first token of a '
                                  'non-comment line); mismatch = error')
    ap.add_argument('--no-git-check', action='store_true',
                    help='do not require a clean git checkout (e.g. a tarball)')
    ap.add_argument('-D', dest='defs', action='append', default=[],
                    help='override NAME=VALUE after the options file (like cmake -D)')
    a = ap.parse_args()

    soem = Path(a.soem)
    defaults, options = upstream_defaults(soem)
    known = set(defaults) | set(options)
    values = dict(defaults)
    flags = dict(options)
    for k, v in initial_cache(a.options, known).items():
        (flags if k in options else values)[k] = v
    for kv in a.defs:
        k, _, v = kv.partition('=')
        if k not in known:
            raise SystemExit('-D %s: not an option of this SOEM version' % k)
        (flags if k in options else values)[k] = v
    for k in flags:
        flags[k] = flags[k].upper() in ('ON', 'YES', 'TRUE', 'Y', '1')
    values['EC_PRIMARY_MAC_ARRAY'] = convert_mac(values['EC_PRIMARY_MAC'], 'EC_PRIMARY_MAC')
    values['EC_SECONDARY_MAC_ARRAY'] = convert_mac(values['EC_SECONDARY_MAC'], 'EC_SECONDARY_MAC')

    tpl = soem / 'include' / 'soem' / 'ec_options.h.in'
    tpl_bytes = tpl.read_bytes()
    text = tpl_bytes.decode('utf-8').replace('\r\n', '\n')
    out_text = configure(text, values)

    git_info = {}
    if not a.no_git_check:
        rc, head = git(soem, 'rev-parse', 'HEAD')
        if rc != 0:
            raise SystemExit('git rev-parse failed in %s: %s (use --no-git-check for a '
                             'non-git copy)' % (soem, head))
        _, desc = git(soem, 'describe', '--tags', '--always')
        _, dirty = git(soem, 'status', '--porcelain')
        git_info = {'commit': head, 'describe': desc, 'dirty': bool(dirty)}
        if dirty:
            raise SystemExit('upstream checkout %s is not pristine (git status --porcelain):\n%s\n'
                             'Never edit third_party/SOEM; keep changes as patches in '
                             'cm/soem_port/patches/.' % (soem, dirty))
        if a.pin:
            pin = None
            for ln in Path(a.pin).read_text(encoding='utf-8').splitlines():
                ln = ln.strip()
                if ln and not ln.startswith('#'):
                    pin = ln.split()[0]
                    break
            if not pin or not head.startswith(pin):
                raise SystemExit('upstream checkout is at %s (%s) but %s pins %s.\n'
                                 'After reviewing an upgrade (cm/soem_port/UPSTREAM.md), update '
                                 'the pin file.' % (head, desc, a.pin, pin))
            git_info['pin'] = pin

    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    old = out.read_text(encoding='utf-8') if out.exists() else None
    state = 'unchanged'
    if old != out_text:
        out.write_text(out_text, encoding='utf-8', newline='\n')
        state = 'written'
    changed = {k: values[k] for k in sorted(values) if k in defaults and values[k] != defaults[k]}
    if a.json:
        side = {
            'generator': 'cm/soem_port/tools/gen_ec_options.py',
            'template': str(tpl).replace('\\', '/'),
            'template_sha256': hashlib.sha256(tpl_bytes).hexdigest(),
            'options_file': str(Path(a.options)).replace('\\', '/'),
            'values': {k: values[k] for k in sorted(values)},
            'changed_from_upstream_default': changed,
            'flags': flags,
            'compile_definitions': [k for k in sorted(flags) if flags[k]],
            'upstream_git': git_info,
            'header_sha256': hashlib.sha256(out_text.encode('utf-8')).hexdigest(),
        }
        js = json.dumps(side, indent=1, sort_keys=True) + '\n'
        jp = Path(a.json)
        if not jp.exists() or jp.read_text(encoding='utf-8') != js:
            jp.write_text(js, encoding='utf-8', newline='\n')
    print('ec_options.h %s (%s); non-default: %s; flags: %s; upstream %s' % (
        state, out, ', '.join('%s=%s' % kv for kv in changed.items()) or 'none',
        ', '.join('%s=%s' % (k, 'ON' if v else 'OFF') for k, v in sorted(flags.items())),
        git_info.get('describe', 'not checked')))
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except CMakeParseError as e:
        sys.exit('parse error: %s' % e)
