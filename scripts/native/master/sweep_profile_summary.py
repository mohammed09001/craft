"""Step 070: the release sweeps of a whole fixture run (a CRAFT_MASTER_TRACE file written by tst_master_fixtures), as distributions and totals.

  python sweep_profile_summary.py <trace>

A sweep longer than ten minutes is counted apart (a machine that went to sleep inside it adds the sleep to a steady clock): it is in the counts and not in the times."""
import math, re, statistics, sys, collections
line = re.compile(r'^\[\s*(\d+) ms\] verifying_release (?P<what>[^:]+): (?P<rest>.*) \[(?P<ms>[\d.e+-]+) ms; (?P<prisms>\d+) prisms in (?P<chunks>\d+) chunks on (?P<workers>\d+) thread\(s\), chunk ms min/median/max (?P<cmin>[\d.e+-]+)/(?P<cmed>[\d.e+-]+)/(?P<cmax>[\d.e+-]+); (?P<unions>\d+) unions, (?P<cuts>\d+) cuts, (?P<imports>\d+) imports; process private memory (?P<mem>[\d.e+-]+) MiB at the most(?:; opposing faces found in (?P<collect>[\d.e+-]+) ms)?(?:; (?P<query>\d+) faces resolved clear by the direct query)?\]$')
def pct(xs, p):
    xs = sorted(xs); return xs[max(1, math.ceil(p / 100 * len(xs))) - 1]
rows = []
for l in open(sys.argv[1], encoding="utf-8", errors="replace"):
    m = line.match(l.rstrip("\n"))
    if m: rows.append(m)
def f(m, k): return float(m[k])
asleep = [m for m in rows if f(m, "ms") > 600000]
rows = [m for m in rows if f(m, "ms") <= 600000]
print(f"sweeps: {len(rows) + len(asleep)} ({len(asleep)} longer than ten minutes, counted apart); with at least one prism: {sum(1 for m in rows if int(m['prisms']) > 0)}")
work = [m for m in rows if int(m["prisms"]) > 0]
tot = lambda k: sum(f(m, k) for m in rows)
print(f"prisms {tot('prisms'):.0f}, chunks {tot('chunks'):.0f}, unions {tot('unions'):.0f}, cuts {tot('cuts'):.0f}, imports {tot('imports'):.0f}")
print(f"time of all sweeps {tot('ms')/1000:.0f} s; of those with prisms {sum(f(m,'ms') for m in work)/1000:.0f} s; of those without {sum(f(m,'ms') for m in rows if int(m['prisms'])==0)/1000:.1f} s")
for name, key in (("prisms per sweep", "prisms"), ("sweep ms", "ms"), ("chunk ms (median of a sweep)", "cmed"), ("chunk ms (slowest of a sweep)", "cmax"), ("private MiB (process, when a chunk finished)", "mem")):
    xs = [f(m, key) for m in work]
    print(f"{name}: P50 {statistics.median(xs):.0f}, P95 {pct(xs,95):.0f}, max {max(xs):.0f} (n = {len(xs)} sweeps with prisms)")
by = collections.defaultdict(lambda: [0, 0.0, 0])
for m in work:
    p = int(m["prisms"]); k = "1-256 (one chunk)" if p <= 256 else "257-1024" if p <= 1024 else "1025-4096" if p <= 4096 else "over 4096"
    by[k][0] += 1; by[k][1] += f(m, "ms"); by[k][2] += p
print("by size: " + "; ".join(f"{k}: {v[0]} sweeps, {v[1]/1000:.0f} s, {v[2]} prisms" for k, v in sorted(by.items())))
ends = collections.Counter()
for m in rows:
    r = m["rest"]
    ends["refused (swept overlap)" if "swept overlap" in r else "not certified" if "not certified" in r or "did not finish" in r else "film written off" if "counted as contact" in r else "clear"] += 1
print("ended: " + ", ".join(f"{k} {v}" for k, v in ends.items()))
left = [re.search(r"(\d+) opposing face\(s\) below the kernel's resolution left out \([\d.e+-]+ mm\^2 in all; at most ([\d.e+-]+) mm\^3", m["rest"]) for m in rows]
left = [x for x in left if x]
print(f"sweeps that left faces out: {len(left)}; faces left out {sum(int(x.group(1)) for x in left)}; the largest volume they could hide {max((float(x.group(2)) for x in left), default=0):.3g} mm^3")
collect = [f(m, "collect") for m in rows if m["collect"] is not None]
if collect:
    withp = [f(m, "collect") for m in rows if m["collect"] is not None and int(m["prisms"]) > 0]
    allms = sum(f(m, "ms") for m in rows if m["collect"] is not None)
    print(f"finding the opposing faces: {sum(collect)/1000:.1f} s of {allms/1000:.0f} s of sweeps ({100*sum(collect)/max(allms,1e-9):.1f} %), over {len(collect)} sweeps; the slowest {max(collect):.0f} ms; P95 {pct(collect,95):.0f} ms")
