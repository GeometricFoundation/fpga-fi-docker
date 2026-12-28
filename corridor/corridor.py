"""The Level 3.3 invariant corridor, simulated again from its published equations (simulated data).

  python3 corridor/corridor.py [--expect corridor/expected.json]

Equations, parameters and claims: M. Medesani and J. Macdonald, "Geometric Foundations of
Invariant Corridors and Governance", v3.3, doi:10.5281/zenodo.18822553, with its appendices
A and B. The last test is about the admissibility appendix, doi:10.5281/zenodo.19577626.
The papers do not give the model of the microgrid, so three simple ones are used here.
"""
import argparse
import json
import math
import random
import sys
from pathlib import Path

NOMINAL = 60.0
PAPER = dict(alpha=0.3, beta=0.4, emax=1.0, kc=0.5, kr=0.2, eta=0.1, zeta=0.05, wmin=0.2, wmax=2.0, dt=0.1,
             enter=0.0, leave=0.0, count=1, level=False)
HYSTERESIS = dict(PAPER, enter=0.05, leave=0.10, count=3)  # section A.3 of the paper
LEVEL = dict(PAPER, level=True)  # the target follows the strain itself: wmax - kc e, not w - kc e
WCRIT, T_DEGRADE, T_RECOVERY, OUTER = 0.5, 5.0, 30.0, 2.0
# Assumed here: rated power in MVA, droop, time constant of the generators in s, gain of the slow control
GRIDS = {"stiff": (10, 0.04, 0.3, 2.0), "medium": (5, 0.05, 0.5, 2.0), "weak": (3, 0.05, 0.8, 1.0)}
EVENTS = [(p, 5.0) for p in (0.2, -0.2, 0.5, -0.5, 1.0, -1.0, 1.5, -1.5)] + [(0.5, h) for h in (8.0, 5.0, 3.0, 2.0)]


def frequency(grid, step, inertia, noise=0.0, seed=0, seconds=300, start=100):
    """Frequency every 0.1 s after a load step in MW: swing equation, droop and a slow integral control."""
    power, droop, lag, slow = GRIDS[grid]
    rng, out, x, mech, integral, wobble, h = random.Random(seed), [], 0.0, 0.0, 0.0, 0.0, 0.01
    for n in range(seconds * 100):
        if n % 10 == 0:
            out.append(NOMINAL * (1 + x))
            wobble += -0.05 * wobble + noise * math.sqrt(0.1) * rng.gauss(0, 1)
        load = (step / power if n >= start * 100 else 0) + wobble
        dx = (mech - load - x) / (2 * inertia)
        mech += h * (integral - x / droop - mech) / lag
        integral -= h * slow * x
        x += h * dx
    return out


class Corridor:
    """The bounded contraction operator: sections 2.1 and B.2 to B.4."""

    def __init__(self, p, w=None, c=NOMINAL):
        self.p, self.w, self.c = dict(p), p["wmax"] if w is None else w, c
        self.quiet, self.recovery, self.switches = 0, False, 0
        self.bounds()

    def bounds(self):
        self.low, self.up = self.c - self.w / 2, self.c + self.w / 2

    def strain(self, x, rate):  # resource and integrity metrics at their best value, which adds no strain
        return min(self.p["alpha"] * abs(x - NOMINAL) + self.p["beta"] * abs(rate), self.p["emax"])

    def update(self, x, e):
        p, before = self.p, self.recovery
        inside = self.low <= x <= self.up
        self.quiet = self.quiet + 1 if e <= p["enter"] else 0
        if self.recovery and (e > p["leave"] or not inside):
            self.recovery = False
        elif self.quiet >= p["count"] and inside:
            self.recovery = True
        self.switches += self.recovery != before
        if p["level"]:
            target = p["wmax"] - p["kc"] * e
        elif self.recovery:
            target = self.w + p["kr"] * min(x - self.low, self.up - x) / self.w
        else:
            target = self.w - p["kc"] * e
        target = min(max(target, p["wmin"]), p["wmax"])
        centre = min(max(x, self.low), self.up)
        self.w += p["eta"] * (target - self.w)
        self.c += p["zeta"] * (centre - self.c)
        self.bounds()


def run(xs, p, noise=0.0, seed=0):
    """[(x, w, c, e)] and the corridor at the end"""
    k, rng, rows, last = Corridor(p), random.Random(seed), [], xs[0]
    for x in xs:
        e = k.strain(x, (x - last) / p["dt"])
        if noise:
            e = min(max(e + rng.gauss(0, noise), 0), p["emax"])
        last = x
        k.update(x, e)
        rows.append((x, k.w, k.c, e))
    return rows, k


def longest(flags):
    best = now = 0
    for f in flags:
        now = now + 1 if f else 0
        best = max(best, now)
    return best * 0.1


def signals():
    """{condition: {(grid, event): frequency}}. The 1 mHz meter lets the strain be exactly zero at rest."""
    exact = {(g, i): frequency(g, *ev) for g in GRIDS for i, ev in enumerate(EVENTS)}
    return {"exact frequency": exact,
            "meter with 1 mHz steps": {k: [round(x, 3) for x in v] for k, v in exact.items()},
            "small load noise": {(g, i): frequency(g, *ev, noise=0.001, seed=i) for g in GRIDS for i, ev in enumerate(EVENTS)}}


def envelope(all_signals):
    """Does the width follow 1.95 - 0.47 e, never stay below 0.5 Hz for 5 s, and come back?"""
    out = {}
    for name, p in (("as published", PAPER), ("as published, with the hysteresis of A.3", HYSTERESIS), ("level form", LEVEL)):
        out[name] = {}
        for condition, data in all_signals.items():
            r = {"runs": 0, "narrower than 0.5 Hz for 5 s": 0, "back to 90% of the full width": 0, "never below 0.2 Hz": 0}
            low, narrow, centres, outside, total, below = 9.0, 0.0, [], 0, 0, 0
            by_grid = dict.fromkeys(GRIDS, 0)
            for (grid, _), xs in data.items():
                rows, _ = run(xs, p)
                after = rows[1000:]
                stay = longest(w < WCRIT for _, w, _, _ in after)
                r["runs"] += 1
                r["narrower than 0.5 Hz for 5 s"] += stay >= T_DEGRADE
                by_grid[grid] += stay >= T_DEGRADE
                r["back to 90% of the full width"] += after[-1][1] >= 0.9 * p["wmax"]
                r["never below 0.2 Hz"] += all(w >= p["wmin"] - 1e-9 for _, w, _, _ in rows)
                low, narrow = min(low, min(w for _, w, _, _ in after)), max(narrow, stay)
                centres.append(sum(c for _, _, c, _ in after) / len(after))
                outside += sum(abs(x - c) > w / 2 for x, w, c, _ in after)
                below += sum(w < 1.95 - 0.47 * e - 0.05 for _, w, _, e in after)
                total += len(after)
            r.update({"narrower than 0.5 Hz for 5 s, by grid": by_grid, "smallest width, Hz": round(low, 3), "longest time below 0.5 Hz, s": round(narrow, 1),
                      "centre, mean Hz": round(sum(centres) / len(centres), 3),
                      "samples outside the corridor, %": round(100 * outside / total, 2),
                      "samples under the published envelope, %": round(100 * below / total, 1)})
            out[name][condition] = r
    return out


def recovery():
    """Width from the minimum to the maximum without any strain: how long, compared with the published 8.2 s."""
    k, times, n = Corridor(PAPER, w=0.2), {}, 0
    while k.w < 1.99 and n < 10000:
        k.update(NOMINAL, 0.0)
        n += 1
        for name, share in (("63%", 0.632), ("90%", 0.9)):
            if name not in times and k.w >= 0.2 + 1.8 * share:
                times[name] = round(n * 0.1, 1)
    return {"seconds to 63% of the way": times["63%"], "seconds to 90% of the way": times["90%"],
            "time constant of the smoothing alone, s": round(-0.1 / math.log(1 - PAPER["eta"]), 2)}


def hysteresis(all_signals):
    """Changes between contraction and recovery with noise on the strain, 12 events on one grid."""
    data = [v for (g, _), v in all_signals["meter with 1 mHz steps"].items() if g == "medium"]
    out = {}
    for name, p, noise in (("no hysteresis, no noise", PAPER, 0), ("no hysteresis, noise 0.02", PAPER, 0.02),
                           ("hysteresis, noise 0.02", HYSTERESIS, 0.02)):
        done = [run(xs, p, noise, i) for i, xs in enumerate(data)]
        out[name] = {"changes": sum(k.switches for _, k in done),
                     "narrowest width, Hz": round(min(w for rows, _ in done for _, w, _, _ in rows), 3)}
    return out


def basin(all_signals):
    """Errors of the state machine for every pair of thresholds, with the definitions of A.2.2."""
    series = [run(xs, PAPER)[0] for xs in all_signals["small load noise"].values()]
    lows = [[w < WCRIT for _, w, _, _ in rows] for rows in series]
    outs = [[abs(x - NOMINAL) > OUTER for x, _, _, _ in rows] for rows in series]

    def episodes(flags):
        found, n = [], 0
        for f in [*flags, False]:
            if f:
                n += 1
            elif n:
                found.append(n)
                n = 0
        return found
    low, out = [n for f in lows for n in episodes(f)], [n for f in outs for n in episodes(f)]

    def errors(found, limit, reference):
        """The machine acts when its timer reaches the limit; an error is an action that the reference does not ask for."""
        wrong = 0
        for n in found:
            timer = acted = 0
            while timer < n and not acted:
                timer += 1
                acted = timer >= limit
            wrong += bool(acted) != (n >= reference)
        return wrong
    degrade, recover = [round(10 + 5 * i) for i in range(19)], [round(100 + 20 * i) for i in range(26)]
    same = {(a, b): errors(low, a, a) + errors(out, b, b) for a in degrade for b in recover}
    fixed = {a: errors(low, a, 50) for a in degrade}
    return {"pairs of thresholds": len(same), "episodes below 0.5 Hz": len(low), "episodes outside 58-62 Hz": len(out),
            "pairs with an error, as defined in A.2.2": sum(v > 0 for v in same.values()),
            "errors if 5 s is taken as the truth": {str(a / 10): v for a, v in fixed.items()}}


def latency(trials, seed=1):
    """Unauthorised writes at random times. The monitor compares the corridor with its own copy, 10 times a second.

    A write at time tb falls between two ticks. At a tick the monitor reads before the update, or after it."""
    out = {}
    calm, stress = [NOMINAL] * 400, [NOMINAL + 0.3] * 400  # 40 s
    attacks = {"L": ("low", -0.5), "U": ("up", 0.5), "c": ("c", 0.2), "w": ("w", -0.5), "kc": ("kc", 0.5),
               "L, put back after 0.05 s": ("low", -0.5)}
    for first in ("monitor first", "update first", "monitor first, parameters compared too"):
        for name, (what, change) in attacks.items():
            for state, xs in (("at rest", calm), ("under stress", stress)):
                rng, seen, times = random.Random(f"{seed} {first} {name} {state}"), 0, []
                for _ in range(trials):
                    k, copy = Corridor(PAPER, w=1.2), Corridor(PAPER, w=1.2)
                    begin, tb = rng.randrange(5, 40), rng.random() * 0.1  # after tick "begin", tb later
                    for n, x in enumerate(xs):
                        if n == begin + 1 and not ("put back" in name and tb + 0.05 < 0.1):
                            if what == "kc":
                                k.p["kc"] += change
                            else:
                                setattr(k, what, getattr(k, what) + change)
                        order = ("update", "look") if first == "update first" else ("look", "update")
                        found = False
                        for act in order:
                            if act == "update":
                                e = k.strain(x, 0)
                                k.update(x, e)
                                copy.update(x, e)
                            elif any(abs(getattr(k, v) - getattr(copy, v)) > 1e-6 for v in ("low", "up", "c", "w")) or (
                                    "parameters" in first and k.p != copy.p):
                                found = True
                                break
                        if found:
                            seen += 1
                            times.append((n - begin) * 0.1 - tb)
                            break
                r = {"detected, %": round(100 * seen / trials, 1)}
                if times:
                    r.update({"mean, s": round(sum(times) / len(times), 3), "largest, s": round(max(times), 3)})
                out[f"{name}, {state}, {first}"] = r
    return out


def binding(trials, seed=2):
    """A permission that can be withdrawn while a change is on its way: valid 10 s, withdrawn 5 s, on average."""
    rng, out = random.Random(seed), {}
    for name, gap in (("checked when it is asked for", None), ("checked 100 ms before the effect", 0.1),
                      ("checked 10 ms before the effect", 0.01), ("checked 1 ms before the effect", 0.001),
                      ("checked and applied in one step", 0.0)):
        wrong = applied = 0
        for _ in range(trials):
            effect = rng.expovariate(1 / 0.5)  # seconds from the request, when the permission was valid
            t, valid, at_check = 0.0, True, None
            check = 0.0 if gap is None else max(effect - gap, 0.0)
            while True:
                nxt = t + rng.expovariate(1 / 10 if valid else 1 / 5)
                if at_check is None and check < nxt:
                    at_check = valid
                if effect < nxt:
                    break
                t, valid = nxt, not valid
            applied += at_check
            wrong += at_check and not valid
        out[name] = {"applied": applied, "applied without permission": wrong}
    return out


def main():
    ap = argparse.ArgumentParser(description="Simulation of the Level 3.3 invariant corridor")
    ap.add_argument("--expect", type=Path, help="fail unless the results equal this file")
    a = ap.parse_args()
    data = signals()
    results = {"envelope": envelope(data), "recovery": recovery(), "hysteresis": hysteresis(data), "basin": basin(data),
               "latency": latency(1000), "binding": binding(100000)}
    # Known answers: the operator keeps the width in its limits, and one-step checks never fail.
    good = all(r["never below 0.2 Hz"] == r["runs"] for v in results["envelope"].values() for r in v.values())
    good &= results["binding"]["checked and applied in one step"]["applied without permission"] == 0
    # Without a disturbance nothing may move.
    rows, _ = run(frequency("medium", 0, 5.0), PAPER)
    good &= all(abs(x - NOMINAL) < 1e-9 and abs(w - 2) < 1e-9 for x, w, _, _ in rows)
    # At steady state the integral control brings the frequency back.
    good &= all(abs(v[-1] - NOMINAL) < 0.02 for v in data["exact frequency"].values())
    Path("results").mkdir(exist_ok=True)
    Path("results/corridor.json").write_text(json.dumps({"schema": "corridor/v1", "data_origin": "simulation",
                                                         "results": results}, indent=2) + "\n", encoding="utf-8")
    print("known answers:", "right" if good else "WRONG")
    print("\nexpected corridor:", json.dumps(results))
    if a.expect:
        same = json.loads(a.expect.read_text(encoding="utf-8"))["corridor"] == results
        print("the results match the published ones" if same else "the results differ from the published ones")
        good &= same
    return int(not good)


if __name__ == "__main__":
    sys.exit(main())
