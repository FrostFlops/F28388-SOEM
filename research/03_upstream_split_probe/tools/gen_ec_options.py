"""Generate soem/ec_options.h from the UNMODIFIED upstream ec_options.h.in
(same substitution CMake's configure_file() does), so the vendored SOEM tree
stays untouched. Usage: python -I gen_ec_options.py <in> <out> [KEY=VAL ...]"""
import re, sys
defaults = {  # upstream CMakeLists.txt:13-47 defaults
 'EC_BUFSIZE':'EC_MAXECATFRAME','EC_MAXBUF':'16','EC_MAXEEPBITMAP':'128',
 'EC_MAXEEPBUF':'EC_MAXEEPBITMAP << 5','EC_LOGGROUPOFFSET':'16','EC_MAXELIST':'64',
 'EC_MAXNAME':'40','EC_MAXSLAVE':'200','EC_MAXGROUP':'2','EC_MAXIOSEGMENTS':'64',
 'EC_MAXMBX':'1486','EC_MBXPOOLSIZE':'32','EC_MAXEEPDO':'0x200','EC_MAXSM':'8',
 'EC_MAXFMMU':'4','EC_MAXLEN_ADAPTERNAME':'128','EC_MAX_MAPT':'1','EC_MAXODLIST':'1024',
 'EC_MAXOELIST':'256','EC_SOE_MAXNAME':'60','EC_SOE_MAXMAPPING':'64',
 'EC_TIMEOUTRET':'2000','EC_TIMEOUTRET3':'EC_TIMEOUTRET * 3','EC_TIMEOUTSAFE':'20000',
 'EC_TIMEOUTEEP':'20000','EC_TIMEOUTTXM':'20000','EC_TIMEOUTRXM':'700000',
 'EC_TIMEOUTSTATE':'2000000','EC_DEFAULTRETRIES':'3',
 'EC_PRIMARY_MAC':'01:01:01:01:01:01','EC_SECONDARY_MAC':'04:04:04:04:04:04'}
src, dst = sys.argv[1], sys.argv[2]
for kv in sys.argv[3:]:
    k, v = kv.split('=', 1); defaults[k] = v
def mac(a):
    b = a.split(':'); return '{0x%s%s, 0x%s%s, 0x%s%s}' % tuple(b)
defaults['EC_PRIMARY_MAC_ARRAY'] = mac(defaults['EC_PRIMARY_MAC'])
defaults['EC_SECONDARY_MAC_ARRAY'] = mac(defaults['EC_SECONDARY_MAC'])
txt = open(src, encoding='utf-8').read()
missing = []
def sub(m):
    k = m.group(1)
    if k not in defaults: missing.append(k); return m.group(0)
    return defaults[k]
out = re.sub(r'@([A-Z0-9_]+)@', sub, txt)
if missing: sys.exit('unknown template vars: %s' % missing)
if re.search(r'#cmakedefine', out): sys.exit('#cmakedefine not handled')
open(dst, 'w', encoding='utf-8', newline='\n').write(out)
