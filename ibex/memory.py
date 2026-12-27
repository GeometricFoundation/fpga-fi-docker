"""Faults in the memory of Ibex with lockstep, and restart from a backup (simulated data).

  python3 ibex/memory.py memory [--faults 3000]      what a wrong bit in memory does, with and without a backup
  python3 ibex/memory.py check                       checks with known answers
  python3 ibex/memory.py crosscheck [--faults 40]    gate netlist against Verilator

An alert restarts the processor and stores are held for two cycles, as in
reaction.py. The restart goes on with the memory as it is, or with the backup
made at the start of the current stage of the program. The twin path computes
every stage again on the same processor, with its own data and another algorithm. The
paranoid system also resets the processor after every turn of a path, holds the
results until the stage is saved and keeps two backups.
"""
import argparse
import random
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import reaction  # noqa: E402
from reaction import binary, resume, resume_golden, verdict  # noqa: E402
from run import driver, expected, ibex, registers  # noqa: E402

# name: (react to alerts, cycles a store is held, 0 same memory or 3 backup, code of the memory, guard), see reaction.h
SYSTEMS = {"same memory, no check bits": (1, 2, 0, 0, 0), "same memory, check bits": (1, 2, 0, 1, 0),
           "backup, no check bits": (1, 2, 3, 0, 0), "backup, check bits": (1, 2, 3, 1, 0),
           "backup, correction": (1, 2, 3, 2, 0), "backup, check bits, watchdog": (1, 2, 3, 1, 1),
           "backup, check bits, watchdog, twin path": (1, 2, 3, 1, 2),
           "backup, no check bits, watchdog, twin path": (1, 2, 3, 0, 2),
           "paranoid, check bits": (1, 2, 3, 1, 3), "paranoid, no check bits": (1, 2, 3, 0, 3)}
BOTH, CORE = "one bit, in memory and backup", "one flip-flop of the processor"
TWIN = "same flip-flop of both cores, one cycle apart"
KINDS = {"one bit": ("ram", 1), "two adjacent bits of a word": ("ram", 3), BOTH: ("ram+backup", 1), CORE: None,
         TWIN: None}


def campaigns():
    """(kind, system) pairs worth a campaign."""
    def useful(kind, how):
        if kind == TWIN:
            return how[2:4] == (3, 1)
        if how[4] == 1:
            return False
        return how[2:4] == (3, 1) if kind == CORE else how[2] == 3 or kind != BOTH
    return [(k, s) for k in KINDS for s in SYSTEMS if useful(k, SYSTEMS[s])]


def words(program, system):
    """({word: last cycle in which the fault-free run reads it}, words of the program itself)"""
    name = binary(program, SYSTEMS[system])
    read = {int(a): int(b) for a, b in map(str.split, driver("resume", name, *map(str, SYSTEMS[system]), "words"))}
    return read, (ibex.BUILD / f"{name}.bin").stat().st_size // 4


def make(program, system, kind, n, seed):
    """Random faults: stored bits of the words that the program contains or reads, or flip-flops."""
    rng = random.Random(f"{seed} {kind}")
    cycles = int(resume_golden(program, SYSTEMS[system])[0]["cycles"])
    if kind == CORE:
        bits = registers()
        return [(rng.randrange(cycles), *rng.choice(bits)) for _ in range(n)]
    if kind == TWIN:
        pairs = reaction.twins(registers())
        return [(rng.randrange(cycles - 1), f"{x[0]}+{y[0]}", x[1])
                for x, y in (rng.choice(pairs) for _ in range(n))]
    read, size = words(program, system)
    used = sorted(set(read) | set(range(size)))
    place, pattern = KINDS[kind]
    places = (39 if SYSTEMS[system][3] else 32) - pattern.bit_length() + 1
    return [(rng.randrange(cycles), f"{place}:{rng.choice(used)}:{pattern << rng.randrange(places):x}", 0)
            for _ in range(n)]


def memory(a):
    results = []
    for program in ibex.PROGRAMS:
        for kind, system in campaigns():
            faults = make(program, system, kind, a.faults, a.seed)
            out = resume(program, SYSTEMS[system], faults)
            extra = sorted(o[4] for o in out if o[1] and o[0] == "done")
            read, size = words(program, system)
            results.append({"program": program, "kind": kind, "system": system, "injected": len(faults),
                            "words": {"program": size, "data": len(set(read) - set(range(size)))},
                            "cycles": int(resume_golden(program, SYSTEMS[system])[0]["cycles"]),
                            "outcomes": dict(sorted(Counter(map(verdict, out)).items())),
                            "restarts": dict(sorted(Counter(str(o[1]) for o in out).items())),
                            "extra_cycles": {"median": extra[len(extra) // 2], "max": extra[-1]} if extra else {}})
            v = results[-1]
            print(f"\n{program}, {kind}, {system}: {v['cycles']} cycles, words {v['words']}\n  {v['outcomes']}\n"
                  f"  restarts {v['restarts']}, extra cycles {v['extra_cycles']}", flush=True)
    summary = {p: {k: {r["system"]: r["outcomes"] for r in results if (r["program"], r["kind"]) == (p, k)}
                   for k in KINDS} for p in ibex.PROGRAMS}
    return reaction.finish(a, {"schema": "fpga-fi-ibex-memory/v1", "fault_model": "wrong bits in one stored word, "
                               "or flips in the processor", "results": results}, summary)


def check(a):
    bad = []
    for program in ibex.PROGRAMS:
        for system, policy in SYSTEMS.items():
            if resume_golden(program, policy)[1] != expected(program):
                bad.append(f"{program}, {system}: wrong results without a fault")
        for kind, system in campaigns():
            policy, faults = SYSTEMS[system], make(program, system, kind, 200, a.seed + 7)
            read, _ = words(program, system)
            out = resume(program, policy, faults)
            for f, x, y in zip(faults, out, resume(program, policy, faults, True)):
                fine = verdict(x) == "right, no restart"
                if x[0] == "unknown" or x[:5] != y[:5]:
                    bad.append(f"{program}, {system} {f}: {x} with the shortcut, {y} without")
                if kind in (CORE, TWIN) or fine:
                    continue
                # A word that is not read again cannot matter, unless the check before a backup finds it.
                if read.get(int(f[1].split(":")[1]), -1) <= f[0] and not (policy[2] == 3 and policy[3]):
                    bad.append(f"{program}, {system} {f}: never read again, but {x}")
                if policy[3] == 2 and kind == "one bit":
                    bad.append(f"{program}, {system} {f}: not corrected, {x}")
        # Every stored bit of one instruction that runs again must raise the alert, and be hidden by correction.
        detect = SYSTEMS["same memory, check bits"]
        half = int(resume_golden(program, detect)[0]["cycles"]) // 2
        size = words(program, "same memory, check bits")[1]
        code = [(half, f"ram:{w}:1", 0) for w in range(size)]
        busy = next(int(f[1].split(":")[1]) for f, o in zip(code, resume(program, detect, code)) if o[1])
        each = [(half, f"ram:{busy}:{1 << b:x}", 0) for b in range(39)]
        seen = sum(o[1] > 0 for o in resume(program, detect, each))
        hidden = sum(verdict(o) == "right, no restart" for o in resume(program, (1, 2, 0, 2, 0), each))
        print(f"{program}: word {busy}, 39 bits flipped one by one: {seen} raise the alert, {hidden} are corrected")
        if seen != 39 or hidden != 39:
            bad.append(f"{program}: a flipped bit was missed")
    print("\n".join(bad[:20]) or "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe, failed = ibex.BUILD / "driver_verilator", False
    for program in ibex.PROGRAMS:
        for kind, system in campaigns():
            policy, faults = SYSTEMS[system], make(program, system, kind, a.faults, a.seed + 8)
            x, y = resume(program, policy, faults, True), resume(program, policy, faults, True, exe)
            diff = [(f, u, v) for f, u, v in zip(faults, x, y) if u != v or u[0] == "unknown"]
            print(f"{program}, {kind}, {system}: {len(faults)} runs, {len(diff)} disagreements", *diff[:4], sep="\n  ")
            failed |= bool(diff)
    return int(failed)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Memory faults and restart from a backup, on Ibex with lockstep")
    ap.add_argument("cmd", choices=("memory", "check", "crosscheck"))
    ap.add_argument("--faults", type=int)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--expect", type=Path, help="memory: fail unless the outcomes equal this file")
    args = ap.parse_args()
    args.faults = args.faults or {"memory": 3000}.get(args.cmd, 40)
    sys.exit({"memory": memory, "check": check, "crosscheck": crosscheck}[args.cmd](args))
