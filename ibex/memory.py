"""Faults in the memory of Ibex with lockstep (simulated data).

  python3 ibex/memory.py memory [--faults 10000]     what a wrong bit in memory does, with four kinds of protection
  python3 ibex/memory.py check                       checks with known answers
  python3 ibex/memory.py crosscheck [--faults 100]   gate netlist against Verilator

The programs are those with checkpoints. An alert restarts the processor and
stores are held for two cycles, as in reaction.py.
"""
import argparse
import random
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import reaction  # noqa: E402
from reaction import resume, resume_golden, verdict  # noqa: E402
from run import driver, expected, ibex  # noqa: E402

# name: (react to alerts, cycles a store is held, reload the memory, code of the memory), see reaction.h
PROTECTION = {"no check bits": (1, 2, 0, 0), "check bits, resume": (1, 2, 0, 1),
              "check bits, resume then reload": (1, 2, 2, 1), "correction, resume then reload": (1, 2, 2, 2)}
KINDS = {"one bit": 1, "two adjacent bits of a word": 3}


def words(program):
    """({word: last cycle in which the fault-free run reads it}, words of the program itself)"""
    lines = driver("resume", f"{program}-resume", *map(str, PROTECTION["no check bits"]), "words")
    read = {int(a): int(b) for a, b in map(str.split, lines)}
    return read, (ibex.BUILD / f"{program}-resume.bin").stat().st_size // 4


def memory_faults(program, policy, kind, n, seed):
    """Random stored bits of the words that the program contains or reads, in random cycles."""
    read, size = words(program)
    used = sorted(set(read) | set(range(size)))
    cycles = int(resume_golden(program, PROTECTION[policy])[0]["cycles"])
    pattern, width = KINDS[kind], 39 if PROTECTION[policy][3] else 32
    places = width - pattern.bit_length() + 1
    rng = random.Random(f"{seed} {kind}")
    return [(rng.randrange(cycles), f"ram:{rng.choice(used)}:{pattern << rng.randrange(places):x}", 0)
            for _ in range(n)]


def word(fault):
    return int(fault[1].split(":")[1])


def memory(a):
    results = []
    for program in ibex.PROGRAMS:
        read, size = words(program)
        used = len(set(read) | set(range(size)))
        print(f"\n{program}: {size} words of program, {used - size} words of data that it reads")
        for kind in KINDS:
            for name, policy in PROTECTION.items():
                faults = memory_faults(program, name, kind, a.faults, a.seed)
                out = resume(program, policy, faults)
                tables = {part: dict(sorted(Counter(verdict(o) for f, o in zip(faults, out)
                                                    if (word(f) < size) == flag).items()))
                          for part, flag in (("program", True), ("data", False))}
                extra = sorted(o[4] for o in out if o[1] and o[0] == "done")
                results.append({"program": program, "kind": kind, "protection": name, "injected": len(faults),
                                "words": {"program": size, "data": used - size}, "outcomes": tables,
                                "restarts": dict(sorted(Counter(str(o[1]) for o in out).items())),
                                "extra_cycles": {"median": extra[len(extra) // 2], "max": extra[-1]} if extra else {}})
                v = results[-1]
                total = Counter(map(verdict, out))
                print(f"\n{program}, {kind}, {name}: {dict(sorted(total.items()))}\n  in the program: {tables['program']}\n"
                      f"  in the data:    {tables['data']}\n  restarts {v['restarts']}, extra cycles {v['extra_cycles']}",
                      flush=True)
    summary = {p: {k: {r["protection"]: r["outcomes"] for r in results if (r["program"], r["kind"]) == (p, k)}
                   for k in KINDS} for p in ibex.PROGRAMS}
    return reaction.finish(a, {"schema": "fpga-fi-ibex-memory/v1", "fault_model": "wrong bits in one stored word",
                               "results": results}, summary)


def check(a):
    bad = []
    for program in ibex.PROGRAMS:
        read, size = words(program)
        for name, policy in PROTECTION.items():
            if resume_golden(program, policy)[1] != expected(program):
                bad.append(f"{program}, {name}: wrong results without a fault")
            for kind in KINDS:
                faults = memory_faults(program, name, kind, 500, a.seed + 7)
                out = resume(program, policy, faults)
                for f, x, y in zip(faults, out, resume(program, policy, faults, True)):
                    if x[:5] != y[:5]:
                        bad.append(f"{program}, {name} {f}: {x} with the shortcut, {y} without")
                    # A word that is not read again cannot matter.
                    if read.get(word(f), -1) <= f[0] and verdict(x) != "right, no restart":
                        bad.append(f"{program}, {name} {f}: never read again, but {x}")
                    if policy[3] == 2 and kind == "one bit" and verdict(x) != "right, no restart":
                        bad.append(f"{program}, {name} {f}: not corrected, {x}")
        # Every stored bit of one instruction that runs again must raise the alert, and be hidden by correction.
        detect = PROTECTION["check bits, resume then reload"]
        half = int(resume_golden(program, detect)[0]["cycles"]) // 2
        code = [(half, f"ram:{w}:1", 0) for w in range(size)]
        busy = next(word(f) for f, o in zip(code, resume(program, detect, code)) if o[1])
        each = [(half, f"ram:{busy}:{1 << b:x}", 0) for b in range(39)]
        seen = sum(o[1] > 0 for o in resume(program, detect, each))
        hidden = sum(verdict(o) == "right, no restart"
                     for o in resume(program, PROTECTION["correction, resume then reload"], each))
        print(f"{program}: word {busy}, 39 bits flipped one by one: {seen} raise the alert, {hidden} are corrected")
        if seen != 39 or hidden != 39:
            bad.append(f"{program}: a flipped bit was missed")
    print("\n".join(bad[:20]) or "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe, failed = ibex.BUILD / "driver_verilator", False
    for program in ibex.PROGRAMS:
        for name, policy in PROTECTION.items():
            for kind in KINDS:
                faults = memory_faults(program, name, kind, a.faults // 2, a.seed + 8)
                x, y = resume(program, policy, faults, True), resume(program, policy, faults, True, exe)
                diff = [(f, u, v) for f, u, v in zip(faults, x, y) if u != v or u[0] == "unknown"]
                print(f"{program}, {name}, {kind}: {len(faults)} runs, {len(diff)} disagreements", *diff[:4], sep="\n  ")
                failed |= bool(diff)
    return int(failed)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Faults in the memory of the Ibex processor with lockstep")
    ap.add_argument("cmd", choices=("memory", "check", "crosscheck"))
    ap.add_argument("--faults", type=int)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--expect", type=Path, help="memory: fail unless the outcomes equal this file")
    args = ap.parse_args()
    args.faults = args.faults or {"memory": 10000}.get(args.cmd, 100)
    sys.exit({"memory": memory, "check": check, "crosscheck": crosscheck}[args.cmd](args))
