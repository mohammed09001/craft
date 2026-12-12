"""Step 096: summarise the raw lines of run_campaign.ps1: per case and build, the outcomes apart (success, refusal, timeout, unverified, other), and for each the sample count, P50, P95, the range and the
coefficient of variation of wall time, process CPU, peak working set and peak private bytes, the thread peak, the kernel counts and the GPU figures.

  python summarize_campaign.py <raw.jsonl> > summary.md
P95 is the nearest-rank percentile; with fewer than 20 samples it is the largest or next largest, and the table says the sample count beside it."""
import json, math, statistics, sys, collections

def pct(xs, p):
    xs = sorted(xs)
    k = max(1, math.ceil(p / 100 * len(xs)))
    return xs[k - 1]

def cell(xs, fmt):
    return f"{fmt % statistics.median(xs)} / {fmt % pct(xs, 95)}"

def cv(xs):
    return 100 * statistics.pstdev(xs) / statistics.mean(xs) if len(xs) > 1 and statistics.mean(xs) else 0.0

def outcome_class(o):
    return o.split(":")[0]

rows = [json.loads(l) for l in open(sys.argv[1], encoding="utf-8") if l.strip()]
head = [r for r in rows if r.get("kind") == "campaign"]
runs = [r for r in rows if r.get("kind") != "campaign"]
print("# Master Mold performance campaign (step 096)\n")
for h in head:
    print(f"- started {h['started']}; machine: {h['machine']}; runs per case and build: {h['runs']}")
    print(f"- baseline: `{h['baseline']}`\n- final: `{h['final']}`")
print("\nWall, CPU and memory are `P50 / P95` over the samples of that outcome class; `n` is the sample count; `cv` the coefficient of variation of the wall time.\n")
groups = collections.OrderedDict()
for r in runs:
    groups.setdefault((r["case"], r["build"], outcome_class(r["outcome"])), []).append(r)
print("| case | build | outcome | n | wall ms | cv % | process CPU s | peak working set MiB | peak private MiB | threads peak | kernel calls | Booleans | GPU dedicated max B | GPU engine max % (counter reads) | input hash |")
print("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
for (case, build, oc), g in groups.items():
    w = [x["wallMs"] for x in g]
    cpu = [x["processCpuS"] for x in g]
    pw = [x["peakWorkingSetMiB"] for x in g]
    pp = [x["peakPrivateMiB"] for x in g]
    th = max(x["threadPeak"] for x in g)
    kc = g[0]["kernelCalls"]
    bo = g[0]["booleans"]
    gm = max(x["gpuDedicatedMaxBytes"] for x in g)
    ge = max(x["gpuEngineUtilMaxPct"] for x in g)
    gr = sum(x.get("gpuCounterReads", 0) for x in g)
    hashes = sorted({x["inputHash"] for x in g})
    sub = sorted({x["outcome"] for x in g})
    print(f"| {case} | {build} | {oc} ({', '.join(sub)}) | {len(g)} | {cell(w, '%.0f')} | {cv(w):.1f} | {cell(cpu, '%.2f')} | {cell(pw, '%.1f')} | {cell(pp, '%.1f')} | {th} | {kc} | {bo} | {gm:.0f} | {ge} ({gr}) | {','.join(hashes)} |")
print("\n## Stage times (ms from the start of the plan, P50 of the successful runs)\n")
for (case, build, oc), g in groups.items():
    if oc != "success":
        continue
    names = [s[0] for s in g[0]["stages"]]
    cols = []
    for i, n in enumerate(names):
        vals = [x["stages"][i][1] for x in g if len(x["stages"]) > i and x["stages"][i][0] == n]
        if vals:
            cols.append(f"{n} {statistics.median(vals):.0f}")
    print(f"- {case}, {build}: " + "; ".join(cols))
print("\n## Baseline against final (P50 of the successful runs)\n")
print("| case | wall ms | process CPU s | peak working set MiB | peak private MiB | same input |")
print("|---|---|---|---|---|---|")
cases = sorted({k[0] for k in groups}, key=lambda c: [k[0] for k in groups].index(c))
for c in cases:
    b = groups.get((c, "baseline", "success"))
    f = groups.get((c, "final", "success"))
    if not b or not f:
        continue
    def m(g, key): return statistics.median(x[key] for x in g)
    same = {x["inputHash"] for x in b} == {x["inputHash"] for x in f}
    print(f"| {c} | {m(b,'wallMs'):.0f} -> {m(f,'wallMs'):.0f} ({100*(m(f,'wallMs')/m(b,'wallMs')-1):+.0f} %) | {m(b,'processCpuS'):.2f} -> {m(f,'processCpuS'):.2f} ({100*(m(f,'processCpuS')/m(b,'processCpuS')-1):+.0f} %) | {m(b,'peakWorkingSetMiB'):.1f} -> {m(f,'peakWorkingSetMiB'):.1f} | {m(b,'peakPrivateMiB'):.1f} -> {m(f,'peakPrivateMiB'):.1f} | {'yes' if same else 'NO'} |")
