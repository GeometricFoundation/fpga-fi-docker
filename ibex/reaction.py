"""Two further questions about Ibex with lockstep (simulated data).

  python3 ibex/reaction.py double [--faults 20000]    two flips in one run: when does lockstep miss them?
  python3 ibex/reaction.py recover [--faults 10000]   does a restart after the alert save the work?
  python3 ibex/reaction.py check                      checks with known answers
  python3 ibex/reaction.py crosscheck [--faults 100]  gate netlist against Verilator
"""
import argparse
import json
import os
import random
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import run as base  # noqa: E402
from run import CORE, DRIVER, FAILURES, SHADOW, driver, golden, group, ibex, outcome, registers, share  # noqa: E402

TWIN = SHADOW + "u_shadow_core."
# name: (react to alerts, cycles a store is held, reload the memory, code of the memory, guard, torus, copies of the arbiter), see reaction.h
POLICIES = {"alerts ignored": (0, 0, 0, 0, 0, 0, 1), "restart, hold 0": (1, 0, 0, 0, 0, 0, 1),
            "restart, hold 1": (1, 1, 0, 0, 0, 0, 1), "restart, hold 2": (1, 2, 0, 0, 0, 0, 1),
            "restart from scratch, hold 2": (1, 2, 1, 0, 0, 0, 1)}


def spread(faults, line, *args, exe=DRIVER):
    """Run the driver on every CPU; one list of output words per fault, in order."""
    order = sorted(range(len(faults)), key=lambda i: line(faults[i])[0])  # runs of a batch start together
    size = min(640, 64 * max(1, len(faults) // (64 * (os.cpu_count() or 1))))  # whole batches, work for every CPU
    if exe != DRIVER:  # Verilator does one run at a time
        size = -(-len(faults) // (os.cpu_count() or 1)) or 1
    parts = [order[k:k + size] for k in range(0, len(faults), size)]
    result = [None] * len(faults)

    def job(part):
        return driver(*args, stdin="".join(line(faults[i])[1] + "\n" for i in part), exe=exe)
    with ThreadPoolExecutor(os.cpu_count() or 1) as ex:
        for part, lines in zip(parts, ex.map(job, parts)):
            if len(lines) != len(part):
                raise SystemExit("driver returned an unexpected number of results")
            for i, text in zip(part, lines):
                result[i] = text.split()
    return result


# ------------------------------------------------------------------ two flips
def multi(program, faults, full=False, exe=DRIVER):
    """As run.inject, for faults made of several (cycle, register, bit)."""
    def line(f):
        return f[0][0], " ".join([str(len(f)), *("{} {} {}".format(*x) for x in f)])
    out = spread(faults, line, "multi", program, *(["full"] if full else []), exe=exe)
    return [[k, *map(int, v[:3]), v[3]] if v else [k] for k, *v in out]


def twins(bits):
    """Main core flip-flops and their copies in the shadow core."""
    known = set(bits)
    pairs = [((r, b), (TWIN + r[len(CORE):], b)) for r, b in bits if r.startswith(CORE)]
    return [p for p in pairs if p[1] in known]


def double_faults(bits, program, n, seed):
    """{kind: list of double faults}"""
    cycles = int(golden(program)[0]["cycles"])
    rng = random.Random(seed)
    pairs = twins(bits)

    def flip(x, c):
        return (c, *x)
    kinds = {"two random flips": [sorted(flip(rng.choice(bits), rng.randrange(cycles)) for _ in range(2))
                                  for _ in range(n)]}
    for name, later in (("same bit of both cores, same instant", 0), ("same bit of both cores, one cycle apart", 1)):
        kinds[name] = []
        for _ in range(n):
            (a, b), c = rng.choice(pairs), rng.randrange(cycles - 1)
            kinds[name].append([flip(a, c), flip(b, c + later)])
    # Every flip-flop of the lockstep block is hit first, then a fault that is known to break the program.
    main = [x for x in bits if not x[0].startswith(ibex.LOCKSTEP)]
    tries = [flip(rng.choice(main), rng.randrange(cycles // 4, cycles)) for _ in range(6000)]
    harmful = [f for f, o in zip(tries, base.inject(program, tries)) if o[0] in FAILURES]
    guard = [x for x in bits if x[0].startswith(ibex.LOCKSTEP)]
    kinds["lockstep block first, then a harmful flip"] = [
        [flip(x, rng.randrange(second[0])), second]
        for x in guard for second in (rng.choice(harmful) for _ in range(max(1, n // len(guard))))]
    return kinds


def double(a):
    bits, results = registers(), []
    print(f"{len(twins(bits))} flip-flops of the main core have a copy in the shadow core")
    for program in ibex.PROGRAMS:
        for kind, faults in double_faults(bits, program, a.faults, a.seed).items():
            out = multi(program, faults)
            count = Counter(map(outcome, out))
            failed = sum(o[0] in FAILURES for o in out)
            silent = [(f, o) for f, o in zip(faults, out) if o[0] in FAILURES and not o[1]]
            # Failures whose alert was already there when the second flip came say nothing about that flip.
            early = sum(o[0] in FAILURES and 0 <= o[2] <= f[1][0] - f[0][0] for f, o in zip(faults, out))
            results.append({"program": program, "kind": kind, "injected": len(faults),
                            "failures_with_alert_before_second_flip": early,
                            "outcomes": dict(sorted(count.items())),
                            "failures": share(failed, len(faults), None),
                            "failures_without_alert": share(len(silent), len(faults), None),
                            "failures_without_alert_by_group": dict(sorted(Counter(
                                group(f[0][1]) for f, _ in silent).items())),
                            "registers": dict(Counter(f[0][1] for f, _ in silent).most_common(12))})
            v = results[-1]
            print(f"\n{program}, {kind}: {len(faults)} pairs, {failed} failures, {len(silent)} without alert "
                  f"({100 * len(silent) / max(failed, 1):.2f}% of the failures), {early} with an alert before the "
                  f"second flip\n  {v['outcomes']}")
            if silent:
                print("  first flip in:", v["failures_without_alert_by_group"], "\n ", v["registers"])
    summary = {p: {r["kind"]: r["outcomes"] for r in results if r["program"] == p} for p in ibex.PROGRAMS}
    return finish(a, {"schema": "fpga-fi-ibex-double/v1", "fault_model": "two bit flips in flip-flops",
                      "results": results}, summary)


# ------------------------------------------------------------------- recovery
def binary(program, policy):
    """The programs that keep a backup of the memory ask for it at the start of each stage."""
    how = POLICIES.get(policy, policy)
    return f"{program}-{'paths' if how[4] >= 2 else 'backup' if how[2] == 3 else 'resume'}"


def resume(program, policy, faults, full=False, exe=DRIVER):
    """policy: a name in POLICIES or its seven numbers. Returns, for each fault,
    [end, restarts, wrong value sent out, final outputs right, extra cycles, trace]"""
    out = spread(faults, lambda f: (f[0], "{} {} {}".format(*f)), "resume", binary(program, policy),
                 *map(str, POLICIES.get(policy, policy)), "full" if full else "fast", exe=exe)
    return [[k, *map(int, v[:4]), v[4]] if v else [k] for k, *v in out]


def resume_golden(program, policy, exe=DRIVER):
    head, *values = driver("resume", binary(program, policy), *map(str, POLICIES.get(policy, policy)), "golden", exe=exe)
    words = head.split()
    return dict(zip(words[::2], words[1::2])), [int(v) for v in values]


def verdict(o):
    if o[0] == "no-input":
        return "stopped, inputs not confirmed"
    restarts, escaped, right = o[1:4]
    if not restarts:
        return "right, no restart" if right and not escaped else "wrong, no restart"
    if not right:
        return "not recovered"
    return "recovered, but a wrong value got out" if escaped else "recovered"


def recover(a):
    bits, results = registers(), []
    for program in ibex.PROGRAMS:
        cycles = int(resume_golden(program, "alerts ignored")[0]["cycles"])
        rng = random.Random(a.seed)
        faults = [(i // len(bits), *bits[i % len(bits)]) for i in rng.sample(range(cycles * len(bits)), a.faults)]
        harmful = None
        for policy in POLICIES:
            out = resume(program, policy, faults)
            if harmful is None:  # the first policy ignores alerts: what the fault does on its own
                harmful = [verdict(o) != "right, no restart" for o in out]
            tables = {name: dict(sorted(Counter(verdict(o) for o, h in zip(out, harmful) if h == flag).items()))
                      for name, flag in (("harmful", True), ("harmless", False))}
            extra = sorted(o[4] for o in out if o[1] and o[0] == "done")
            results.append({"program": program, "policy": policy, "cycles": cycles, "injected": len(faults), **tables,
                            "restarts": dict(sorted(Counter(str(o[1]) for o in out).items())),
                            "extra_cycles": {"median": extra[len(extra) // 2], "max": extra[-1]} if extra else {}})
            v = results[-1]
            print(f"\n{program}, {policy}: {cycles} cycles, {len(faults)} faults\n  harmful faults:  {v['harmful']}\n"
                  f"  harmless faults: {v['harmless']}\n  restarts {v['restarts']}, extra cycles {v['extra_cycles']}")
    summary = {p: {r["policy"]: {k: r[k] for k in ("harmful", "harmless")} for r in results if r["program"] == p}
               for p in ibex.PROGRAMS}
    return finish(a, {"schema": "fpga-fi-ibex-recovery/v1", "fault_model": "one bit flip in one flip-flop",
                      "results": results}, summary)


def finish(a, doc, summary, chosen=lambda known: known):
    doc = {**doc, "data_origin": "simulation", "seed": a.seed, "ibex_commit": ibex.PINS["commit"],
           "harness_sha256": {n: base.sha256((HERE / n).read_bytes().replace(b"\r\n", b"\n"))
                              for n in ("driver.cpp", "reaction.h", "harness.sv", "run.py", "reaction.py", "memory.py", "compile.py",
                                        "programs/main.c", "programs/resume.c", "programs/paths.c")}}
    some = [p for p in ibex.PROGRAMS if p in summary] if len(summary) < len(ibex.PROGRAMS) else []
    if getattr(a, "part", (1, 1))[1] > 1:
        some = [*some, str(a.part[0])]
    out = Path("results") / f"ibex-{'-'.join([a.cmd, *some])}.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    print(f"\nexpected {a.cmd}:", json.dumps(summary, sort_keys=True))
    if a.expect:
        known = chosen(json.loads(a.expect.read_text(encoding="utf-8"))[a.cmd])
        if {p: known.get(p) for p in summary} != summary:
            print("the outcomes differ from the published ones")
            return 1
        print("the outcomes match the published ones")
    return 0


# --------------------------------------------------------------------- checks
def check(a):
    bits, bad = registers(), []
    for program in ibex.PROGRAMS:
        for policy in POLICIES:
            info, values = resume_golden(program, policy)
            if values != base.expected(program):
                bad.append(f"{program}, {policy}: {values}")
        print(program, "with checkpoints:", info, values[:4])
        # A pair whose second flip undoes the first at once must change nothing.
        cycles = int(golden(program)[0]["cycles"])
        rng = random.Random(a.seed + 5)
        undone = [[(c, *x), (c, *x)] for c, x in ((rng.randrange(cycles), rng.choice(bits)) for _ in range(300))]
        moved = [o for o in multi(program, undone) if outcome(o) != "masked"]
        print(f"  {len(undone)} flips undone at once, {len(moved)} leave a trace")
        bad += [f"{program}: undone flip gives {o}" for o in moved[:3]]
        # The shortcuts (stop when the outcome is certain) must not change any outcome.
        for kind, faults in double_faults(bits, program, 200, a.seed + 6).items():
            faults = random.Random(a.seed).sample(faults, 200)
            for f, x, y in zip(faults, multi(program, faults), multi(program, faults, True)):
                if outcome(x) != outcome(y) or x[2] != y[2]:
                    bad.append(f"{program}, {kind} {f}: {x} with the shortcut, {y} without")
        cycles = int(info["cycles"])
        faults = [(rng.randrange(cycles - 4), *rng.choice(bits)) for _ in range(500)]
        for policy in POLICIES:
            for f, x, y in zip(faults, resume(program, policy, faults), resume(program, policy, faults, True)):
                if x[:5] != y[:5]:
                    bad.append(f"{program}, {policy} {f}: {x} with the shortcut, {y} without")
    print("\n".join(bad[:20]) or "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe, bits, failed = ibex.BUILD / "driver_verilator", registers(), False

    def compare(name, x, y):
        nonlocal failed
        unknown = sum(v[0] == "unknown" for v in y)
        diff = [(u, v) for u, v in zip(x, y) if v[0] != "unknown" and [u[0].replace("masked", "latent"), *u[1:]] != v]
        print(f"{name}: {len(x)} runs, {len(diff)} disagreements, {unknown} not reachable", *diff[:4], sep="\n  ")
        failed |= bool(diff or unknown)
    for program in ibex.PROGRAMS:
        for kind, faults in double_faults(bits, program, a.faults, a.seed + 1).items():
            faults = random.Random(a.seed).sample(faults, a.faults)
            compare(f"{program}, {kind}", multi(program, faults, True), multi(program, faults, True, exe))
        for policy in ("restart, hold 0", "restart, hold 2"):
            info = resume_golden(program, policy)
            if info != resume_golden(program, policy, exe):
                print(f"{program}, {policy}: the fault-free runs differ")
                failed = True
            rng = random.Random(a.seed + 2)
            faults = [(rng.randrange(int(info[0]["cycles"])), *rng.choice(bits)) for _ in range(a.faults)]
            compare(f"{program}, {policy}", resume(program, policy, faults, True),
                    resume(program, policy, faults, True, exe))
    return int(failed)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Double faults and recovery on the Ibex processor with lockstep")
    ap.add_argument("cmd", choices=("double", "recover", "check", "crosscheck"))
    ap.add_argument("--faults", type=int)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--expect", type=Path, help="double, recover: fail unless the outcomes equal this file")
    args = ap.parse_args()
    args.faults = args.faults or {"double": 20000, "recover": 10000}.get(args.cmd, 100)
    sys.exit({"double": double, "recover": recover, "check": check, "crosscheck": crosscheck}[args.cmd](args))
