"""Faults in the memory of Ibex with lockstep, and restart from a backup (simulated data).

  python3 ibex/memory.py memory [--faults 3000]      what a wrong bit in memory does, with and without a backup
  python3 ibex/memory.py check                       checks with known answers
  python3 ibex/memory.py crosscheck [--faults 40]    gate netlist against Verilator

--program crc does only one of the programs, --part K N only every N-th campaign from the K-th.

An alert restarts the processor and stores are held for two cycles, as in
reaction.py. The restart goes on with the memory as it is, or with the backup
made at the start of the current stage of the program. The twin path computes
every stage again on the same processor, with its own data and another algorithm. The
paranoid system also resets the processor after every turn of a path, holds the
results until the stage is saved and keeps two backups. Its inputs come from one
source without a check, or from two or three sources that must agree before a
value reaches the two paths. The last systems run each path on a processor and a
memory of its own, and one of them has a spare memory. With the torus, the shape of
the memory confines each path (see reaction.h). The arbiter, which is everything outside
the processors that compares, counts and switches, gets faults of its own: once as a
single copy, once with three copies that vote.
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

# name: (react to alerts, cycles a store is held, 0 same memory or 3 backup, code of the memory, guard, torus,
# copies of the arbiter), see reaction.h
SYSTEMS = {"same memory, no check bits": (1, 2, 0, 0, 0, 0, 1), "same memory, check bits": (1, 2, 0, 1, 0, 0, 1),
           "backup, no check bits": (1, 2, 3, 0, 0, 0, 1), "backup, check bits": (1, 2, 3, 1, 0, 0, 1),
           "backup, correction": (1, 2, 3, 2, 0, 0, 1), "backup, check bits, watchdog": (1, 2, 3, 1, 1, 0, 1),
           "backup, check bits, watchdog, twin path": (1, 2, 3, 1, 2, 0, 1),
           "backup, no check bits, watchdog, twin path": (1, 2, 3, 0, 2, 0, 1),
           "paranoid, check bits": (1, 2, 3, 1, 3, 0, 1), "paranoid, no check bits": (1, 2, 3, 0, 3, 0, 1),
           "paranoid, check bits, two sources": (1, 2, 3, 1, 4, 0, 1),
           "paranoid, check bits, three sources": (1, 2, 3, 1, 5, 0, 1),
           "two processors, two memories": (1, 2, 3, 1, 6, 0, 1),
           "two processors, two memories and a spare": (1, 2, 3, 1, 7, 0, 1),
           "paranoid, no check bits, torus": (1, 2, 3, 0, 3, 1, 1),
           "three sources, torus": (1, 2, 3, 1, 5, 1, 1), "two processors and a spare, torus": (1, 2, 3, 1, 7, 1, 1),
           "two processors and a spare, torus, three arbiters": (1, 2, 3, 1, 7, 1, 3)}
BOTH, CORE = "one bit, in memory and backup", "one flip-flop of the processor"
TWIN = "same flip-flop of both cores, one cycle apart"
KINDS = {"one bit": ("ram", 1), "two adjacent bits of a word": ("ram", 3), BOTH: ("ram+backup", 1), CORE: None,
         TWIN: None}
# Wrong inputs: who sends it (a bit for each source), whether the check bits fit, how many times, what is wrong
# (one bit, any value, an allowed value, one bit on the wire, an old record), and what must happen with two
# and with three sources ("" if it depends on the value).
RIGHT, STOP, WRONG = "right, no restart", "stopped, inputs not confirmed", "wrong, no restart"
SOURCES = {"input: one source, one wrong bit once": (1, 0, 1, "bit", RIGHT, RIGHT),
           "input: one source, one wrong bit always": (1, 0, 99, "bit", STOP, RIGHT),
           "input: one source, wrong value once": (1, 1, 1, "allowed", RIGHT, RIGHT),
           "input: one source, wrong value always": (1, 1, 99, "allowed", STOP, STOP),
           "input: two sources, same wrong value": (3, 1, 99, "allowed", WRONG, STOP),
           "input: all sources, same wrong bit on the wire": (7, 1, 99, "wire", WRONG, STOP),
           "input: all sources, same old record": (7, 1, 99, "old", WRONG, STOP),
           "input: all sources, same wrong value of any size": (7, 1, 99, "any", WRONG, ""),
           "input: all sources, same wrong value that is allowed": (7, 1, 99, "allowed", WRONG, WRONG)}
BUFFER = "input: one bit after the check, on the way to one path"
CELL, STUCK = "for good: one memory cell stuck", "for good: one flip-flop stuck"
ADDRESS = "one wrong address wire, for one access"
# Only the torus has walkers: a wrong total, and a walker that says "closed" whatever it finds.
TWO, TOTAL = "one bit in each of two words", "one bit of the total that a walker expects"
BLIND = "one walker always says closed, and one wrong bit in memory"
LATE = "right, found by the round after the end"
# Faults in the arbiter, and how many of its copies they hit.
ARBITER = {"arbiter: one control bit": 1, "arbiter: one bit of a value it holds": 1, "arbiter: one control bit stuck for good": 1,
           "arbiter: same control bit in two of three copies": 2, "arbiter: same control bit in all three copies": 3,
           "arbiter: one judge always says no": 1, "arbiter: one judge always says yes, and one wrong bit in memory": 1,
           "arbiter: two of three judges always say yes, and one wrong bit in memory": 2}
KINDS.update(dict.fromkeys([*SOURCES, BUFFER, CELL, STUCK, ADDRESS, TWO, TOTAL, BLIND, *ARBITER]))


def runs(kind, system, n):
    """Fewer for inputs, which have few different outcomes, and for lasting faults, which run to the end;
    more for the same fault in both cores, where a wrong result is rare."""
    if kind == TWIN and SYSTEMS[system][5]:
        return 10 * n
    return n // 6 if kind in SOURCES or kind == BUFFER else n // 3 if kind in (CELL, STUCK) or "stuck" in kind or "says no" in kind else n


def campaigns(part=(1, 1)):
    """(kind, system) pairs worth a campaign, or one part of them: every N-th from the K-th."""
    def useful(kind, how):
        if kind in ARBITER:
            return how[4:6] == (7, 1) and ARBITER[kind] <= how[6]
        if how[6] > 1:  # without a fault in the arbiter its copies change nothing, see check()
            return False
        if kind in SOURCES or kind == BUFFER:
            return how[3:5] in ((1, 3), (1, 4), (1, 5)) and not how[5]
        if kind in (CELL, STUCK):
            return how[3:5] in ((1, 5), (1, 6), (1, 7)) or how[5]
        if kind in (TOTAL, BLIND):
            return how[5]
        if kind == TWO:
            return how[5] or how[3:5] == (1, 5)
        if kind == ADDRESS:
            return how[3:5] in ((1, 0), (1, 2), (0, 3), (1, 5), (1, 7))
        if how[3:5] in ((1, 3), (1, 4), (1, 6)):  # they differ from others only in inputs and spare
            return False
        if kind == TWIN:
            return how[2:4] == (3, 1) or how[5]
        if how[4] == 1:
            return False
        return how[2:4] == (3, 1) or how[4] == 3 if kind == CORE else how[2] == 3 or kind != BOTH
    return [(k, s) for k in KINDS for s in SYSTEMS if useful(k, SYSTEMS[s])][part[0] - 1::part[1]]


def result(o):
    """verdict(), but a run without all results says whether a wrong value got out."""
    v = verdict(o)
    if o[0] == "late" and v == RIGHT:
        return LATE
    if v != "not recovered":
        return v
    return "wrong value got out, no recovery" if o[2] else "stopped, no wrong value got out"


def words(program, system):
    """({word: last cycle in which the fault-free run reads it}, words of the program itself)"""
    name = binary(program, SYSTEMS[system])
    read = {int(a): int(b) for a, b in map(str.split, driver("resume", name, *map(str, SYSTEMS[system]), "words"))}
    return read, (ibex.BUILD / f"{name}.bin").stat().st_size // 4


def make(program, system, kind, n, seed):
    """Random faults: stored bits of the words that the program contains or reads, or flip-flops."""
    rng = random.Random(f"{seed} {kind}")
    cycles = int(resume_golden(program, SYSTEMS[system])[0]["cycles"])
    if kind in (CORE, TWIN, STUCK, ADDRESS) and SYSTEMS[system][5]:
        # A fault in a processor that is held in reset does nothing: only the cycles in which it runs.
        lines = driver("resume", binary(program, SYSTEMS[system]), *map(str, SYSTEMS[system]), "busy")
        busy = [c for a, b in (map(int, x.split()) for x in lines) for c in range(a, b + 1)]
    else:
        busy = range(cycles)
    if kind in ARBITER:
        hit = {1: (1, 2, 4), 2: (3, 5, 6), 3: (7,)}[ARBITER[kind]] if SYSTEMS[system][6] == 3 else (1,)
        if "judge" in kind:
            used = [w + 2048 * k for k in range(2) for w in range(words(program, system)[1])]
            yes = "yes" in kind
            return [(rng.randrange(cycles), f"judge:{rng.choice(hit)}:{int(yes)}:{rng.choice(used)}:{(1 << rng.randrange(39)) * yes:x}", 0)
                    for _ in range(n)]
        fields = [x.split() for x in driver("resume", binary(program, SYSTEMS[system]), *map(str, SYSTEMS[system]), "arbiter")]
        bits = [(k, b) for k, group, width in fields for b in range(int(width)) if (group == "D") == ("value" in kind)]
        return [(rng.randrange(cycles), "arbiter:{}:{}:{}:{}".format(rng.choice(hit), *rng.choice(bits),
                                                                     rng.choice((2, 3)) if "stuck" in kind else 0), 0) for _ in range(n)]
    if kind == CORE:
        bits = registers()
        return [(rng.choice(busy), *rng.choice(bits)) for _ in range(n)]
    if kind == ADDRESS:
        return [(rng.choice(busy), f"address:{rng.randrange(2)}:{rng.randrange(11)}", 0) for _ in range(n)]
    if kind == STUCK:
        bits, cpus = registers(), 2 if SYSTEMS[system][4] >= 6 else 1
        return [(rng.choice(busy), f"stuck:{rng.randrange(cpus)}:{rng.randrange(2)}:{r}", b)
                for r, b in (rng.choice(bits) for _ in range(n))]
    if kind == TWIN:
        pairs = reaction.twins(registers())
        return [(rng.choice(busy[:-1]), f"{x[0]}+{y[0]}", x[1])
                for x, y in (rng.choice(pairs) for _ in range(n))]
    if kind in SOURCES or kind == BUFFER:
        size, last = map(int, driver("resume", binary(program, SYSTEMS[system]), *map(str, SYSTEMS[system]), "inputs")[0].split())
        if kind == BUFFER:
            return [(rng.randrange(last), f"buffer:{rng.randrange(2)}:{rng.randrange(size)}:{1 << rng.randrange(39):x}", 0)
                    for _ in range(n)]
        who, valid, times, what = SOURCES[kind][:4]
        values, out = ibex.inputs(program), []
        for _ in range(n):
            word, mask = rng.randrange(size), 1 << rng.randrange(32)
            if what in ("any", "allowed", "old"):
                top = 2**32 - 1 if what == "any" else ibex.LARGEST[program]
                mask = values[word] ^ rng.choice([rng.randrange(values[word] or 1), rng.randint(values[word], top)])
                mask = mask or values[word] ^ (values[word] - 1 if values[word] else 1)
            out.append((0, f"source:{who}:{word}:{mask:x}:{valid}:{times}:{int(what == 'wire')}:{int(what == 'old')}", 0))
        return out
    read, size = words(program, system)
    guard, torus = SYSTEMS[system][4:6]
    memories = 2 if guard >= 6 or torus else 1
    used = sorted(set(read) | {w + 2048 * k for k in range(memories) for w in range(size)})
    if kind == CELL:
        places = [divmod(rng.choice(used), 2048) for _ in range(n)]
        if guard < 6:  # one physical memory; with the torus, half of it for each path
            places = [(0, w + 1024 * k) for k, w in places]
        return [(rng.randrange(cycles), f"cell:{k}:{w}:{rng.randrange(32)}:{rng.randrange(2)}", 0) for k, w in places]
    bits = 39 if SYSTEMS[system][3] else 32
    if kind == TOTAL:
        return [(rng.randrange(cycles), f"total:{rng.randrange(2)}:{rng.randrange(2)}:{rng.randrange(64)}", 0) for _ in range(n)]
    if kind == BLIND:
        return [(rng.randrange(cycles), f"blind:{rng.randrange(2)}:{rng.choice(used)}:{1 << rng.randrange(bits):x}", 0)
                for _ in range(n)]
    if kind == TWO:
        return [(rng.randrange(cycles), "ram2:" + ":".join(f"{w}:{1 << rng.randrange(bits):x}" for w in rng.sample(used, 2)), 0)
                for _ in range(n)]
    place, pattern = KINDS[kind]
    places = (39 if SYSTEMS[system][3] else 32) - pattern.bit_length() + 1
    return [(rng.randrange(cycles), f"{place}:{rng.choice(used)}:{pattern << rng.randrange(places):x}", 0)
            for _ in range(n)]


def memory(a):
    results = []
    for program in a.program:
        for kind, system in campaigns(a.part):
            faults = make(program, system, kind, runs(kind, system, a.faults), a.seed)
            out = resume(program, SYSTEMS[system], faults)
            extra = sorted(o[4] for o in out if o[1] and o[0] == "done")
            read, size = words(program, system)
            results.append({"program": program, "kind": kind, "system": system, "injected": len(faults),
                            "words": {"program": size, "data": sum(w % 2048 >= size for w in read)},
                            "cycles": int(resume_golden(program, SYSTEMS[system])[0]["cycles"]),
                            "outcomes": dict(sorted(Counter(map(result, out)).items())),
                            # Part of the wrong ones: nothing wrong got out, but the system never came to an end.
                            "hung_without_wrong_value": sum(o[0] == "hang" and not o[2] and not o[1] for o in out),
                            "restarts": dict(sorted(Counter(str(o[1]) for o in out).items())),
                            "extra_cycles": {"median": extra[len(extra) // 2], "max": extra[-1]} if extra else {}})
            v = results[-1]
            print(f"\n{program}, {kind}, {system}: {v['cycles']} cycles, words {v['words']}\n  {v['outcomes']}\n"
                  f"  restarts {v['restarts']}, extra cycles {v['extra_cycles']}, hung {v['hung_without_wrong_value']}", flush=True)
            if SYSTEMS[system][4] >= 3 and kind not in SOURCES:  # the few that still go wrong, to look at them
                for f, o in [x for x in zip(faults, out) if "wrong" in result(x[1]) and "no wrong" not in result(x[1])][:5]:
                    print("  wrong:", f, o, flush=True)
    done = campaigns(a.part)
    summary = {p: {k: {r["system"]: r["outcomes"] for r in results if (r["program"], r["kind"]) == (p, k)}
                   for k in KINDS if k in dict(done)} for p in a.program}

    def same_part(known):  # the published outcomes of the campaigns done here
        return {p: {k: {s: known.get(p, {}).get(k, {}).get(s) for j, s in done if j == k} for k in summary[p]} for p in summary}
    return reaction.finish(a, {"schema": "fpga-fi-ibex-memory/v1", "fault_model": "wrong bits in one stored word, "
                               "flips in the processor, wrong inputs, or a cell or flip-flop stuck for good", "results": results}, summary, same_part)


def check(a):
    bad = []
    for program in a.program:
        for system, policy in SYSTEMS.items():
            if resume_golden(program, policy)[1] != expected(program):
                bad.append(f"{program}, {system}: wrong results without a fault")
        for kind, system in campaigns(a.part):
            policy, faults = SYSTEMS[system], make(program, system, kind, 64 if KINDS[kind] is None else 200, a.seed + 7)
            read, _ = words(program, system)
            out = resume(program, policy, faults)
            for f, x, y in zip(faults, out, resume(program, policy, faults, True)):
                fine = verdict(x) == "right, no restart"
                if x[0] == "unknown" or x[:5] != y[:5]:
                    bad.append(f"{program}, {system} {f}: {x} with the shortcut, {y} without")
                if kind in SOURCES and policy[4] >= 4 and result(x) != (SOURCES[kind][policy[4]] or result(x)):
                    bad.append(f"{program}, {system} {f}: {x}")
                if kind in SOURCES and policy[4] < 4 and not x[2]:
                    bad.append(f"{program}, {system} {f}: the wrong input did not matter, {x}")
                if kind == BUFFER and (x[2] or not x[3]):
                    bad.append(f"{program}, {system} {f}: {x}")
                if kind == CELL and policy[4] == 7 and (x[2] or not x[3]):
                    bad.append(f"{program}, {system} {f}: the spare memory did not help, {x}")
                if kind == ADDRESS and policy[5] and policy[3] and (x[2] or not x[3]):
                    bad.append(f"{program}, {system} {f}: left its place, {x}")
                if policy[5] and (KINDS[kind] or kind in (TWO, TOTAL, BLIND)) and (
                        x[2] or not x[3] or not (x[1] or x[0] == "late")):
                    bad.append(f"{program}, {system} {f}: a wrong bit stayed hidden in the ring, {x}")
                if kind in ARBITER and policy[6] == 3 and (x[2] or not x[3]):
                    bad.append(f"{program}, {system} {f}: the other arbiters did not help, {x}")
                if KINDS[kind] is None or fine:
                    continue
                # A word that is not read again cannot matter, unless the check before a backup finds it.
                if read.get(int(f[1].split(":")[1]), -1) <= f[0] and not (policy[2] == 3 and policy[3]) and not policy[5]:
                    bad.append(f"{program}, {system} {f}: never read again, but {x}")
                if policy[3] == 2 and kind == "one bit":
                    bad.append(f"{program}, {system} {f}: not corrected, {x}")
        # Without a fault in the arbiter, three copies must do exactly what one does.
        one, three = "two processors and a spare, torus", "two processors and a spare, torus, three arbiters"
        for kind in ("one bit", CORE, ADDRESS, CELL, STUCK) if a.part[0] == 1 else ():
            faults = make(program, one, kind, 64, a.seed + 9)
            for f, x, y in zip(faults, resume(program, SYSTEMS[one], faults), resume(program, SYSTEMS[three], faults)):
                if x != y:
                    bad.append(f"{program}, {kind} {f}: {x} with one arbiter, {y} with three")
        # Every stored bit of one instruction that runs again must raise the alert, and be hidden by correction.
        detect = SYSTEMS["same memory, check bits"]
        half = int(resume_golden(program, detect)[0]["cycles"]) // 2
        size = words(program, "same memory, check bits")[1]
        code = [(half, f"ram:{w}:1", 0) for w in range(size)]
        busy = next(int(f[1].split(":")[1]) for f, o in zip(code, resume(program, detect, code)) if o[1])
        each = [(half, f"ram:{busy}:{1 << b:x}", 0) for b in range(39)]
        seen = sum(o[1] > 0 for o in resume(program, detect, each))
        hidden = sum(verdict(o) == "right, no restart" for o in resume(program, (1, 2, 0, 2, 0, 0, 1), each))
        print(f"{program}: word {busy}, 39 bits flipped one by one: {seen} raise the alert, {hidden} are corrected")
        if seen != 39 or hidden != 39:
            bad.append(f"{program}: a flipped bit was missed")
    shown = Counter()
    for text in bad:  # a few of each sort
        sort = (text.split(" (")[0], text.split("'")[1].split(":")[0] if "'" in text else "")
        shown[sort] += 1
        if shown[sort] <= 3:
            print(text)
    print(f"{len(bad)} errors" if bad else "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe, failed = ibex.BUILD / "driver_verilator", False
    for program in a.program:
        for kind, system in campaigns(a.part):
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
    ap.add_argument("--program", nargs="+", choices=ibex.PROGRAMS, default=ibex.PROGRAMS)
    ap.add_argument("--part", nargs=2, type=int, default=(1, 1), metavar=("K", "N"))
    ap.add_argument("--expect", type=Path, help="memory: fail unless the outcomes equal this file")
    args = ap.parse_args()
    args.faults = args.faults or {"memory": 3000}.get(args.cmd, 40)
    sys.exit({"memory": memory, "check": check, "crosscheck": crosscheck}[args.cmd](args))
