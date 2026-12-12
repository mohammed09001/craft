"""Step 070: the profile of the release sweeps of one or more planner traces (CRAFT_MASTER_TRACE files): for every sweep the opposing faces, the prisms and chunks, the time of the chunks, the
Booleans and imports, the memory, what was left out and how it ended.

  python sweep_profile.py <trace> [<trace> ...]

A trace line of a sweep reads  "[ t ms] verifying_release <what>: N opposing face(s) ... [E ms; P prisms in C chunks on W thread(s), chunk ms min/median/max a/b/c; U unions, I cuts, M imports; process private memory X MiB at the most]"."""
import re, sys

line = re.compile(r'^\[\s*(\d+) ms\] verifying_release (?P<what>[^:]+): (?P<rest>.*) \[(?P<ms>[\d.e+-]+) ms; (?P<prisms>\d+) prisms in (?P<chunks>\d+) chunks on (?P<workers>\d+) thread\(s\), chunk ms min/median/max (?P<cmin>[\d.e+-]+)/(?P<cmed>[\d.e+-]+)/(?P<cmax>[\d.e+-]+); (?P<unions>\d+) unions, (?P<cuts>\d+) cuts, (?P<imports>\d+) imports; process private memory (?P<mem>[\d.e+-]+) MiB at the most(?:; opposing faces found in (?P<collect>[\d.e+-]+) ms)?(?:; (?P<query>\d+) faces resolved clear by the direct query)?\]$')
print("| trace | sweep | opposing faces | prisms | chunks | threads | sweep ms | chunk ms min / median / max | unions | cuts | imports | private MiB (process, max) | left out | ended |")
print("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
for path in sys.argv[1:]:
    name = path.replace("\\", "/").split("/")[-1]
    for l in open(path, encoding="utf-8", errors="replace"):
        m = line.match(l.rstrip("\n"))
        if not m:
            continue
        rest = m["rest"]
        faces = re.match(r"(\d+) opposing face", rest)
        left = re.search(r"(\d+) opposing face\(s\) below the kernel's resolution left out \(([\d.e+-]+) mm\^2 in all; at most ([\d.e+-]+) mm\^3", rest)
        ended = "refused" if "swept overlap" in rest or "not certified" in rest else ("film written off" if "counted as contact" in rest else "clear/verified")
        print(f"| {name} | {m['what']} | {faces.group(1) if faces else '?'} | {m['prisms']} | {m['chunks']} | {m['workers']} | {float(m['ms']):.0f} | {float(m['cmin']):.0f} / {float(m['cmed']):.0f} / {float(m['cmax']):.0f} | {m['unions']} | {m['cuts']} | {m['imports']} | {float(m['mem']):.0f} | {(left.group(1) + ' faces, <= ' + left.group(3) + ' mm^3') if left else '-'} | {ended} |")
