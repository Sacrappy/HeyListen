"""LAG1: split each frame of a job trace by whether the cloth solve job 0x80166100 did its work (longest such job >= 30 us) or was held;
medians of first late actor, tail end, frame length, 0x80166100 total us. python -I lag_split.py trace..."""
import sys, statistics as S
import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import jobtrace as J
THR=float(sys.argv[1])
for path in sys.argv[2:]:
    names, host, window, recs = J.load(path)
    op = {}; jobs = []
    for t, ty, th, a, b in recs:
        if ty == 22: op[(th, a)] = (t, b & 0xffffffff)
        elif ty == 23:
            s = op.pop((th, a), None)
            if s: jobs.append((s[0], t, th, a, s[1]))
    jobs.sort()
    st = sorted(j[0] for j in jobs if j[4] == 0x83ad04e0 and (j[3] & 0xffffff) == 0x287480)
    g = {'solved': [], 'held': []}
    for i in range(1, len(st) - 1):
        t0, t1 = st[i], st[i + 1]
        J2 = [j for j in jobs if t0 <= j[0] < t1]
        cl = [(j[1] - j[0]) / 1e3 for j in J2 if j[4] == 0x80166100]
        if not cl: continue
        late = [j[0] for j in J2 if j[4] == 0x83af59c0]; tail = [j[1] for j in J2 if j[4] == 0x83af6150]
        if not late or not tail: continue
        g['solved' if sum(cl) >= THR else 'held'].append(((t1 - t0) / 1e3, (min(late) - t0) / 1e3, (max(tail) - t0) / 1e3, sum(cl)))
    for k, v in g.items():
        if v: print("%s %-6s n=%3d frame %.0f late1 %.0f tail_end %.0f cloth_phase_us %.0f us" % (path.split('/')[-1][:14], k, len(v), *[S.median(x[i] for x in v) for i in range(4)]))
