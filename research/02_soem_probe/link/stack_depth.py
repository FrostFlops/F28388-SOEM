"""Worst-case stack depth from `armofd --call_graph` XML (TI ARM CGT 20.2.7).

Usage: python -I stack_depth.py <callgraph.xml> <root-function>
Prints the deepest call chain from <root> and lists recursion / indirect
calls / functions without stack info (those make the bound a lower bound).
Probe helper for research/02_soem_probe; reads only the given file.
"""
import sys
import xml.etree.ElementTree as ET


def main():
    path, root = sys.argv[1], sys.argv[2]
    tree = ET.parse(path)
    funcs = {}
    for f in tree.iter("function"):
        name = (f.findtext("name") or "").strip()
        if not name:
            continue
        ss = f.findtext("stack_size")
        info = {
            "stack": int(ss, 16) if ss else None,
            "callees": [c.text.strip() for c in f.findall("callee") if c.text and c.text.strip()],
            "indirect": (f.findtext("makes_indirect_call") or "").strip() == "true",
            "anon_callee": any(not (c.text or "").strip() for c in f.findall("callee")),
        }
        # several entries with same name (e.g. per object) -> keep the largest
        if name in funcs and (funcs[name]["stack"] or 0) >= (info["stack"] or 0):
            continue
        funcs[name] = info

    memo, on_path = {}, set()
    recursion, unknown, indirect = set(), set(), set()

    def depth(fn):
        if fn in memo:
            return memo[fn]
        if fn in on_path:
            recursion.add(fn)
            return (0, [fn + "(recursion)"])
        info = funcs.get(fn)
        if info is None:
            unknown.add(fn)
            return (0, [fn + "(?)"])
        if info["stack"] is None:
            unknown.add(fn)
        if info["indirect"] or info["anon_callee"]:
            indirect.add(fn)
        on_path.add(fn)
        best = (0, [])
        for c in info["callees"]:
            d = depth(c)
            if d[0] > best[0]:
                best = d
        on_path.discard(fn)
        res = ((info["stack"] or 0) + best[0], [f"{fn}[{info['stack']}]"] + best[1])
        memo[fn] = res
        return res

    total, chain = depth(root)
    print(f"worst-case stack from {root}: {total} bytes (0x{total:x})")
    print("chain: " + " -> ".join(chain))
    print("recursion:", sorted(recursion) or "none")
    print("indirect/anonymous calls in:", sorted(indirect) or "none")
    print("no stack info / not in graph:", sorted(unknown) or "none")
    top = sorted(((v["stack"] or 0, k) for k, v in funcs.items()), reverse=True)[:15]
    print("largest frames:", ", ".join(f"{k}={s}" for s, k in top))


if __name__ == "__main__":
    main()
