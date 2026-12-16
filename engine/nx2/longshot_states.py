"""Longshot's contributed pipeline state lists (HKSTATE2) converted into HeyListen's (HKSTATE1), so that HeyListen's first start
prepares them before the title (hookshot_pipeline_states_shipped.bin). No game code in either: shader hashes, formats and state.

The NVN -> Vulkan format choices and the topology are learnt from HeyListen lists recorded on the player's own GPU (and the list
HeyListen ships): every record that both a HeyListen list and a Longshot list hold says which Vulkan format (and output type) the
player's build makes of each NVN target format. A record with a format never seen is left out and counted. Where one NVN format
was made into more than one Vulkan format, each seen choice is written (at most --most records per Longshot record).

    python -I nx2/longshot_states.py --learn <heylisten list>... --longshot <longshot lists>... --out <shipped.bin>
"""
import argparse, collections, itertools, lzma, struct, sys

V1, V2 = 528, 552

def load(path):
    d = open(path, 'rb').read()
    if d[:6] == b'\xfd7zXZ\x00':
        d = lzma.decompress(d)
    magic = d[:8]
    size = struct.unpack_from('<I', d, 8)[0]
    body = d[12:]
    return magic, size, [body[i:i + size] for i in range(0, len(body) - size + 1, size)]

def p1(r):
    u = struct.unpack_from
    return dict(code=u('<4Q', r, 0), variant=u('<Q', r, 32)[0], mesh=u('<I', r, 40)[0], topo=u('<I', r, 44)[0],
                n=u('<I', r, 48)[0], samples=u('<I', r, 52)[0], depth=u('<I', r, 56)[0], has_depth=u('<I', r, 60)[0],
                cf=u('<8I', r, 64), ct=u('<8B', r, 96), rest=r[104:384], ans=r[388:524])

def p2(r):
    u = struct.unpack_from
    return dict(code=u('<4Q', r, 0), variant=u('<Q', r, 32)[0], mesh=u('<I', r, 40)[0], topo=u('<I', r, 44)[0],
                n=u('<I', r, 48)[0], samples=u('<I', r, 52)[0], has_depth=u('<I', r, 56)[0], depth=u('<I', r, 60)[0],
                tf=u('<8I', r, 64), vf=u('<8I', r, 96), rest=r[128:408], ans=r[408:544], kind=u('<I', r, 544)[0])

def key(x):
    return (x['code'], x['variant'], x['mesh'], x['n'], x['samples'], x['has_depth'], x['rest'], x['ans'])

def write_v1(y, topo, depth, colours):
    r = bytearray(V1)
    struct.pack_into('<4Q', r, 0, *y['code'])
    struct.pack_into('<Q', r, 32, y['variant'])
    struct.pack_into('<6I', r, 40, y['mesh'], topo, y['n'], y['samples'], depth, y['has_depth'])
    cf = [c[0] for c in colours] + [0] * (8 - len(colours))
    ct = [c[1] for c in colours] + [0] * (8 - len(colours))
    struct.pack_into('<8I', r, 64, *cf)
    struct.pack_into('<8B', r, 96, *ct)
    r[104:384] = y['rest']          # blend, vertex input, strides, divisors, blend_en, chmask, poly, depth clamp, a2c
    struct.pack_into('<I', r, 384, 0)   # pad
    r[388:524] = y['ans']           # answers and questions, the same layout in both
    return bytes(r)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--learn', nargs='+', required=True)
    ap.add_argument('--longshot', nargs='+', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--most', type=int, default=4)
    a = ap.parse_args()

    mine, H = [], {}
    for f in a.learn:
        m, s, rs = load(f)
        if (m, s) != (b'HKSTATE1', V1):
            sys.exit('%s: not a HeyListen list' % f)
        for r in rs:
            mine.append(r)
            x = p1(r)
            H.setdefault(key(x), []).append(x)
    L, skipped_files = [], 0
    for f in a.longshot:
        m, s, rs = load(f)
        if (m, s) != (b'HKSTATE2', V2):
            skipped_files += 1
            continue
        L += [p2(r) for r in rs]

    fm = collections.defaultdict(collections.Counter)
    dm = collections.defaultdict(collections.Counter)
    tm = collections.defaultdict(collections.Counter)
    matched = 0
    for y in L:
        if y['kind']:
            continue
        for x in H.get(key(y), ()):
            matched += 1
            for i in range(y['n']):
                fm[(y['tf'][i], y['vf'][i])][(x['cf'][i], x['ct'][i])] += 1
            if y['has_depth']:
                dm[y['depth']][x['depth']] += 1
            tm[(y['mesh'], y['topo'])][x['topo']] += 1

    out, seen = [], set()
    for r in mine:
        if r not in seen:
            seen.add(r), out.append(r)
    base = len(out)
    mine_set = set(mine)
    why = collections.Counter()
    for y in L:
        if y['kind']:
            why['compute (HeyListen keeps its own)'] += 1
            continue
        if (y['mesh'], y['topo']) not in tm:
            why['topology never seen'] += 1
            continue
        topo = tm[(y['mesh'], y['topo'])].most_common(1)[0][0]
        depth = 0
        if y['has_depth']:
            if y['depth'] not in dm:
                why['depth format never seen'] += 1
                continue
            depth = dm[y['depth']].most_common(1)[0][0]
        slots = []
        for i in range(y['n']):
            c = fm.get((y['tf'][i], y['vf'][i]))
            if not c:
                break
            total = sum(c.values())   # (a choice made in a tenth of the records or more: else the usual one only)
            slots.append([k for k, n in c.most_common() if n * 10 >= total] or [c.most_common(1)[0][0]])
        if len(slots) != y['n']:
            why['colour format never seen'] += 1
            continue
        made = 0
        for combo in itertools.product(*slots) if slots else [()]:
            if made >= a.most:
                break
            rec = write_v1(y, topo, depth, list(combo))
            made += 1
            if rec in mine_set:
                why['(already in the HeyListen lists: same bytes)'] += 1
            if rec not in seen:
                seen.add(rec), out.append(rec)
    with open(a.out, 'wb') as f:
        f.write(b'HKSTATE1' + struct.pack('<I', V1))
        for r in out:
            f.write(r)
    print('learnt from %d HeyListen records (%d matched a Longshot one): %d colour formats, %d depth, %d topologies'
          % (len(mine), matched, len(fm), len(dm), len(tm)))
    print('Longshot: %d records (%d lists of another version left out)' % (len(L), skipped_files))
    print('written: %d records (%d HeyListen\'s own, %d new from Longshot)' % (len(out), base, len(out) - base))
    for k, v in why.most_common():
        print('  left out: %d, %s' % (v, k))

if __name__ == '__main__':
    main()
