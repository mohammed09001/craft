"""Compares two fixture reports of tst_master_fixtures (CRAFT_FIXTURE_REPORT json files).

    python -I scripts/native/master/compare_fixtures.py BASELINE.json NEW.json

Prints the successes and passes of each, the fixtures whose outcome changed, the fixtures that fail, and the sum of the plan times. Exit code 0 when no outcome changed and none fails,
1 when one did, 2 when a report is missing or is not a fixture report. A missing report is said in a line, not a traceback: the usual cause is that the run did not finish (a test that
timed out writes no report; see run-tests-awake.ps1 for the machine sleeping part-way through).
"""
import json
import sys


def load(path):
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return {(x["class"], x["name"]): x for x in data["fixtures"]}
    except FileNotFoundError:
        print(f"{path}: not found (the fixture run did not finish and wrote no report)")
    except (ValueError, KeyError, TypeError) as error:
        print(f"{path}: not a fixture report ({type(error).__name__}: {error})")
    return None


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    old, new = load(argv[1]), load(argv[2])
    if old is None or new is None:
        return 2
    successes = lambda m: sum(1 for x in m.values() if x["actual"] == "success")
    passes = lambda m: sum(1 for x in m.values() if x["pass"])
    seconds = lambda m: round(sum(x["planMs"] for x in m.values()) / 1000)
    print(f"fixtures {len(old)} / {len(new)}")
    print(f"successes {successes(old)} / {successes(new)}; passing {passes(old)} / {passes(new)}; sum of plan times {seconds(old)} s / {seconds(new)} s")
    changed = [(k, old[k]["actual"], new[k]["actual"]) for k in new if k in old and old[k]["actual"] != new[k]["actual"]]
    missing = [k for k in new if k not in old] + [k for k in old if k not in new]
    failing = [k for k, x in new.items() if not x["pass"]]
    for k, a, b in changed:
        print(f"CHANGED {k[0]} / {k[1]}: {a} -> {b}")
    for k in missing:
        print(f"ONLY IN ONE REPORT {k[0]} / {k[1]}")
    for k in failing:
        print(f"FAILING {k[0]} / {k[1]}: {new[k]['actual']}")
    if not (changed or missing or failing):
        print("no outcome changed, none fails")
    return 1 if (changed or missing or failing) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
