"""Applies RULE.md to the runs of signal.cpp: python judge.py FOLDER [--restart] [--json FILE]

--restart: the runs were made with the restart after the alert (fourth arrangement).

Reads main-waiting.txt, main-working.txt, shadow-waiting.txt and shadow-working.txt.
"""
import json
import re
import sys
from collections import Counter
from pathlib import Path

SECOND, WATCH = 200, 180
FFS = {"main": 2363, "shadow": 3223}  # register bits that can be hit
ORDER = ["none", "restart", "brief", "conflict_once", "conflict", "conflict_caught", "flash", "stuck_main", "stuck_side",
         "stuck_red", "local_plan", "late_clock", "short_clearance", "wrong_plan", "unclassified"]


def good(t):
    """The plan of citylab/engine.py for offset 45, written again on its own."""
    c = (t - 45) % 90
    return "M" if c < 50 else "S" if 55 <= c < 85 else "R"


def hurried(seen):
    """The green passes from one street to the other with fewer than 5 seconds of red."""
    return bool(re.search("MR{0,4}S|SR{0,4}M", seen))


def rule(seen, first):
    """Effect of 180 letters that begin at second `first`."""
    x = seen.count("X")
    if x:
        return "conflict" if x > 1 else "conflict_once"
    if seen == "".join(good(first + k) for k in range(WATCH)):
        return "none"
    last, at = seen[-90:], first + WATCH - 90
    for c, e in (("F", "flash"), ("M", "stuck_main"), ("S", "stuck_side"), ("R", "stuck_red")):
        if last == c * 90:
            return e
    for late in range(90):
        if last == "".join(good(at + k - late) for k in range(90)):
            return {0: "brief", 30: "local_plan"}.get(late, "late_clock")
    if hurried(last):
        return "short_clearance"
    return "wrong_plan" if "F" not in last else "unclassified"


def guarded(seen, first, dog):
    """The same with a monitor of both greens and a watchdog. Whichever acts first makes the lamps flash."""
    x = seen.find("X")
    if x >= 0 and (dog < 0 or first + x < dog):
        return "conflict_caught"
    return "flash" if dog >= 0 else rule(seen, first)


def restarted(seen, first, dog, alert, restarts):
    """Lockstep with restart."""
    if restarts > 3:
        return "flash"
    if alert >= 0:
        wrong = [s for k, s in enumerate(seen) if s != good(first + k)]
        if set(wrong) <= {"R"} and len(wrong) <= 6 * restarts and dog < 0:
            return "restart" if wrong else "none"
    return guarded(seen, first, dog)


def read(path):
    for line in path.read_text().splitlines():
        flip, seen, alert, dog, shorts, end = [s.strip() for s in line.split("|")][:6]
        cycle, reg, bit = flip.split()
        if len(seen) != WATCH:
            raise SystemExit("bad line: " + line)
        yield int(cycle), reg, int(bit), seen, int(alert), int(dog), int(shorts), end


def main_restart(folder):
    out, facts = [], {}
    for group in ("waiting", "working"):
        for part, name in (("main", "main"), ("shadow", "second")):
            path = folder / f"{part}-{group}.txt"
            tally, notes, count = Counter(), Counter(), [int(x.split("|")[6]) for x in path.read_text().splitlines()]
            for (cycle, reg, bit, seen, alert, dog, shorts, end), n in zip(read(path), count):
                first = cycle // SECOND
                tally[restarted(seen, first, dog, alert, n)] += 1
                notes["runs"] += 1
                notes["alert"] += alert >= 0
                notes[f"restarts {n}"] += 1
                notes["back on the path"] += end == "same"
                notes["first alert in the last 10 seconds watched"] += alert >= (first + WATCH - 10) * SECOND
                notes["too little red between the greens, at least once"] += hurried(seen)
                notes["both greens for less than a second"] += bool(shorts & 2)
            out.append((f"lockstep with restart, faults in the {name} processor", group, dict(tally)))
            facts[f"{part}-{group}"] = dict(notes)
    return out, facts


def main(folder):
    out, facts = [], {}
    for group in ("waiting", "working"):
        plain, watched, locked = Counter(), Counter(), {}
        for part in ("main", "shadow"):
            tally, notes = Counter(), Counter()
            for cycle, reg, bit, seen, alert, dog, shorts, end in read(folder / f"{part}-{group}.txt"):
                first = cycle // SECOND
                bare = rule(seen, first)
                if part == "main":
                    plain[bare] += 1
                    watched[guarded(seen, first, dog)] += 1
                tally["flash" if alert >= 0 else guarded(seen, first, dog)] += 1
                notes["runs"] += 1
                notes["back on the path"] += end == "same"
                notes["alert"] += alert >= 0
                notes["false alarm: alert, lamps right"] += alert >= 0 and bare == "none"
                notes["lamps wrong, no alert"] += alert < 0 and bare != "none"
                notes["too little red between the greens, at least once"] += hurried(seen)
                notes["both greens for less than a second"] += bool(shorts & 2)
                wrong = next((k for k in range(WATCH) if seen[k] != good(first + k)), None)
                notes["alert after the second of the first wrong lamp"] += wrong is not None and alert >= (first + wrong + 1) * SECOND
            locked[part] = tally
            facts[f"{part}-{group}"] = dict(notes)
        out += [("nothing", group, dict(plain)), ("monitor and watchdog", group, dict(watched)),
                ("lockstep, faults in the main processor", group, dict(locked["main"])),
                ("lockstep, faults in the second processor", group, dict(locked["shadow"]))]
    return out, facts


if __name__ == "__main__":
    rows, facts = (main_restart if "--restart" in sys.argv else main)(Path(sys.argv[1]))
    for name, group, count in rows:
        n = sum(count.values())
        print(f"{group:8} {name:55} " + "  ".join(f"{e} {count[e]} ({100 * count[e] / n:.2f}%)" for e in ORDER if count.get(e)))
    for k, v in facts.items():
        print(k, v)
    if "--json" in sys.argv:
        Path(sys.argv[sys.argv.index("--json") + 1]).write_text(json.dumps({"rows": rows, "facts": facts}, indent=1), encoding="utf-8")
