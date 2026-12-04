"""LAG1: per frame (a frame = from one run of the frame-start fence 0x287480 to the next), in us from the frame's start: the actors'
first job 0x800b3ce0, the first late actor 0x83af59c0, the end of the tail 0x83af6150, the last physics piece 0x8004fe90 end, the
last 0x80048090 end before the next frame's start; medians over the frames of the trace; and the main thread's waits (lr 80706d40
and 802ead44) a frame. python -I lag_span.py trace..."""
import sys, statistics as S
import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import jobtrace as J
def run(path):
    names, host, window, recs = J.load(path)
    main = [i for i, n in names.items() if 'MainThread' in n]
    op = {}; jobs = []; mw = {}; wt = {0x80706d40: 0, 0x802ead44: 0}
    for t, ty, th, a, b in recs:
        if ty == 22: op[(th, a)] = (t, b & 0xffffffff)
        elif ty == 23:
            s = op.pop((th, a), None)
            if s: jobs.append((s[0], t, th, a, s[1]))
        elif th in main and ty == 1: mw[th] = (t, b & 0xffffffff)
        elif th in main and ty == 2:
            s = mw.pop(th, None)
            if s and s[1] in wt: wt[s[1]] += t - s[0]
    jobs.sort()
    st = sorted(j[0] for j in jobs if j[4] == 0x83ad04e0 and (j[3] & 0xffffff) == 0x287480)
    out = {k: [] for k in ('frame', 'act1', 'late1', 'tail_end', 'piece_end', 'lastdrv_end', 'phys_after_late')}
    for i in range(1, len(st) - 1):
        t0, t1 = st[i], st[i + 1]
        J2 = [j for j in jobs if t0 <= j[0] < t1]
        def first(f): 
            x = [j[0] for j in J2 if j[4] == f]; return (min(x) - t0) / 1e3 if x else None
        def lastend(f):
            x = [j[1] for j in J2 if j[4] == f]; return (max(x) - t0) / 1e3 if x else None
        out['frame'].append((t1 - t0) / 1e3)
        for k, v in (('act1', first(0x800b3ce0)), ('late1', first(0x83af59c0)), ('tail_end', lastend(0x83af6150)),
                     ('piece_end', lastend(0x8004fe90)), ('lastdrv_end', lastend(0x80048090))):
            if v is not None: out[k].append(v)
        late = first(0x83af59c0)
        if late is not None:   # (physics work that ends after the late actors began)
            out['phys_after_late'].append(sum(min(j[1], t1) - max(j[0], t0 + late * 1e3) for j in J2 if j[4] in (0x8004fe90, 0x80048090) and j[1] > t0 + late * 1e3 and j[0] < t1 and (j[0] - t0) / 1e3 > 1500 and (j[0] - t0) / 1e3 < 4200) / 1e3)
    n = len(out['frame'])
    r = {k: (S.median(v) if v else float('nan')) for k, v in out.items()}
    r['n'] = n; r['w80706'] = wt[0x80706d40] / 1e6 / max(n, 1); r['w802'] = wt[0x802ead44] / 1e6 / max(n, 1)
    return r
if __name__ == '__main__':
    for p in sys.argv[1:]:
        try:
            r = run(p)
            print("%-34s n=%3d frame %.0f | act1 %.0f late1 %.0f tail_end %.0f piece_end %.0f lastdrv_end %.0f phys_after_late %.0f us | wait 80706d40 %.2f 802ead44 %.2f ms/frame" % (
                p.split('/')[-1][:34], r['n'], r['frame'], r['act1'], r['late1'], r['tail_end'], r['piece_end'], r['lastdrv_end'], r['phys_after_late'], r['w80706'], r['w802']))
        except Exception as e:
            print(p, "ERR", e)
