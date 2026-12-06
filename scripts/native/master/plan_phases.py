"""Where the time of a Master Mold plan goes, by fixture class (step 055).

Reads a planner trace (CRAFT_MASTER_TRACE=<file>, one plan after another, each starting with "analyzing_geometry checking the source mesh") and the fixture report of the same run
(CRAFT_FIXTURE_REPORT=<json>; its plans are the fixtures that are not the "prep" classes, in the same order) and prints, for each class and route, the median plan time and the share of it spent in
discovery of the flat seams, in flat constructions that failed before the curved search, in the census, in the curved search, and in the construction and verification that ended the plan.

    python plan_phases.py <trace> <fixtures.json>
"""
import collections
import json
import re
import statistics
import sys


def read_plans(path):
    plans, cur = [], None
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r"\[\s*(\d+) ms\] (\w+) (.*)", line)
        if not m:
            continue
        t, stage, text = int(m.group(1)), m.group(2), m.group(3)
        if text.startswith("checking the source mesh"):
            cur = []
            plans.append(cur)
        if cur is not None:
            cur.append((t, stage, text))
    return plans


def phases(plan):
    end = max(t for t, _, _ in plan)
    census = [t for t, _, x in plan if x.startswith("counting the mold")]
    seam = [t for t, _, x in plan if x.startswith("choosing the seam")]
    search = [t for t, _, x in plan if x.startswith("searching a curved") or x.startswith("refining the curved")]
    builds = [t for t, _, x in plan if x.startswith("building the halves around a curved seam")]
    discovery = seam[0] if seam else 0
    if not census:
        return "flat", end, discovery, end - discovery, 0, 0, 0
    last_build = builds[-1] if builds else end
    first_search = search[0] if search else last_build
    return "curved", end, discovery, census[0] - discovery, first_search - census[0], last_build - first_search, end - last_build


def main():
    plans = read_plans(sys.argv[1])
    fixtures = [f for f in json.load(open(sys.argv[2], encoding="utf-8"))["fixtures"] if not f["class"].startswith("prep")]
    if len(plans) != len(fixtures):
        sys.exit("%d plans in the trace, %d fixtures that plan: not the same run" % (len(plans), len(fixtures)))
    by = collections.defaultdict(list)
    for plan, fixture in zip(plans, fixtures):
        by[fixture["class"]].append(phases(plan))
    print("class                      n route    plan s | discovery | flat builds | census | curved search | build and verify  (medians of each share of the plan)")
    for cls, rows in sorted(by.items()):
        for route in ("flat", "curved"):
            r = [x for x in rows if x[0] == route]
            if not r:
                continue
            share = lambda i: 100 * statistics.median(x[i] / x[1] for x in r if x[1] > 0)
            if route == "flat":
                print("%-24s %3d flat   %7.2f | %8.1f %% | %24.1f %%" % (cls, len(r), statistics.median(x[1] for x in r) / 1000, share(2), share(3)))
            else:
                print("%-24s %3d curved %7.2f | %8.1f %% | %10.1f %% | %5.1f %% | %12.1f %% | %14.1f %%" % (cls, len(r), statistics.median(x[1] for x in r) / 1000, share(2), share(3), share(4), share(5), share(6)))


if __name__ == "__main__":
    main()
