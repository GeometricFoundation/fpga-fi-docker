"""Fault injection campaigns on the Ibex processor with lockstep (simulated data).

  python3 ibex/run.py campaign [--faults 60000]    one campaign per program
  python3 ibex/run.py check                        checks with known answers
  python3 ibex/run.py crosscheck [--faults 500]    gate netlist against Verilator
"""
import argparse
import json
import os
import random
import subprocess
import sys
import zlib
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
import compile as ibex  # noqa: E402
from fi_sim.campaign import canonical, sha256  # noqa: E402
from fi_sim.stats import wilson  # noqa: E402

DRIVER = HERE / "build" / "driver"
FAILURES = ("wrong", "trap", "hang")
SHADOW = ibex.LOCKSTEP + "u_ibex_lockstep."
CORE = "u_dut.u_ibex_core."
GROUPS = (("register file", "main", "u_dut.gen_regfile_ff."),
          ("fetch", "main", CORE + "if_stage_i."), ("decode and control", "main", CORE + "id_stage_i."),
          ("multiply and divide", "main", CORE + "ex_block_i."), ("load and store", "main", CORE + "load_store_unit_i."),
          ("write-back", "main", CORE + "wb_stage_i."), ("control registers", "main", CORE + "cs_registers_i."),
          ("clock control", "main", "u_dut."),
          ("shadow core", "lockstep", SHADOW + "u_shadow_core."),
          ("shadow register file", "lockstep", SHADOW + "gen_shadow_regfile_ff."),
          ("delay and comparison", "lockstep", ibex.LOCKSTEP))


def group(reg):
    if reg.startswith(ibex.LOCKSTEP):
        return next(g for g, part, prefix in GROUPS if part == "lockstep" and reg.startswith(prefix))
    return next(g for g, _, prefix in GROUPS if reg.startswith(prefix))


def driver(cmd, program, *args, stdin="", exe=DRIVER):
    p = subprocess.run([str(exe), cmd, str(ibex.BUILD / f"{program}.bin"), *args], input=stdin,
                       capture_output=True, text=True)
    if p.returncode:
        raise SystemExit(f"driver failed: {p.stderr or p.stdout}")
    return p.stdout.splitlines()


def registers():
    """[(name, bit)] for every flip-flop of the processor."""
    return sorted((n, int(b)) for n, b in map(str.split, driver("list", "crc")))


def unused(bits):
    """Flip-flops dropped by the mapping to gates because no logic reads them."""
    before = ibex.flip_flops()
    if not before.issuperset(bits):
        raise SystemExit("the mapping to gates renamed a register")
    return sorted(before.difference(bits))


def inject(program, faults, full=False, exe=DRIVER):
    """Outcome of each (cycle, register, bit), in order, using every CPU:
    [kind, alert bits, cycles to the alert, cycles to the first different store, trace]"""
    order = sorted(range(len(faults)), key=lambda i: faults[i][0])  # runs of a batch start together
    size = 640
    parts = [order[k:k + size] for k in range(0, len(faults), size)]

    def job(part):
        text = "".join("{} {} {}\n".format(*faults[i]) for i in part)
        return driver("run", program, *(["full"] if full else []), stdin=text, exe=exe)
    result = [None] * len(faults)
    with ThreadPoolExecutor(os.cpu_count() or 1) as ex:
        for part, lines in zip(parts, ex.map(job, parts)):
            if len(lines) != len(part):
                raise SystemExit("driver returned an unexpected number of results")
            for i, line in zip(part, lines):
                k, *v = line.split()
                result[i] = [k, *map(int, v[:3]), v[3]] if v else [k]
    return result


def golden(program, exe=DRIVER):
    head, *values = driver("golden", program, exe=exe)
    words = head.split()
    return dict(zip(words[::2], words[1::2])), [int(v) for v in values]


def expected(program):
    """Results of the programs in main.c, computed in Python."""
    x = {"crc": 1, "matrix": 2, "sort": 3}[program]

    def value():
        nonlocal x
        x = (x * 1664525 + 1013904223) % 2**32
        return x
    if program == "crc":
        data = b"".join(value().to_bytes(4, "little") for _ in range(16))
        return [zlib.crc32(data[:n]) for n in (16, 32, 48, 64)]
    if program == "matrix":
        a, b = [[0] * 6 for _ in range(6)], [[0] * 6 for _ in range(6)]
        for i in range(6):
            for j in range(6):
                a[i][j] = value() >> 16
                b[i][j] = value() >> 16
        return [sum(a[i][k] * b[k][j] for k in range(6)) % 2**32 for i in range(6) for j in range(6)]
    return sorted(value() % 1000003 for _ in range(24))


def sample(bits, info, n, seed):
    space = len(bits) * int(info["cycles"])
    picks = random.Random(seed).sample(range(space), min(n, space))
    return [(i // len(bits), *bits[i % len(bits)]) for i in picks], space


def share(k, n, space):
    lo, hi = wilson(k, n, 0.95, space)
    return {"count": k, "of": n, "rate": round(k / n, 6), "interval": [round(lo, 6), round(hi, 6)]}


def outcome(o):
    """An alert makes the difference between masked and latent meaningless."""
    return "correct+alert" if o[1] and o[0] in ("masked", "latent") else o[0] + ("+alert" if o[1] else "")


def one_campaign(bits, program, n, seed):
    info, _ = golden(program)
    faults, space = sample(bits, info, n, seed)
    table = {g: Counter() for g, _, _ in GROUPS}
    delay, lead, silent = Counter(), Counter(), []
    for f, o in zip(faults, inject(program, faults)):
        table[group(f[1])][outcome(o)] += 1
        if o[0] in FAILURES:
            if o[1]:
                delay[o[2]] += 1
                if o[3] >= 0:
                    lead[o[2] - o[3]] += 1
            else:
                silent.append([*f, o[0]])
    size = Counter(group(reg) for reg, _ in bits)
    parts = {}
    for part in ("main", "lockstep"):
        c = sum((table[g] for g, p, _ in GROUPS if p == part), Counter())
        total, failed = sum(c.values()), sum(c[k] + c[k + "+alert"] for k in FAILURES)
        parts[part] = {"flip_flops": sum(size[g] for g, p, _ in GROUPS if p == part), "injected": total,
                       "outcomes": dict(sorted(c.items())),
                       "failures": share(failed, total, None),
                       "failures_without_alert": share(sum(c[k] for k in FAILURES), total, None),
                       "alert_without_failure": share(c["correct+alert"], total, None)}
    return {"program": program, "program_sha256": sha256((ibex.BUILD / f"{program}.bin").read_bytes()),
            "seed": seed, "cycles": int(info["cycles"]), "fault_free_trace": info["trace"],
            "fault_space": space, "injected": len(faults), "parts": parts,
            "groups": {g: {"part": p, "flip_flops": size[g], "injected": sum(table[g].values()),
                           "outcomes": dict(sorted(table[g].items()))} for g, p, _ in GROUPS},
            "failures_without_alert": silent,
            "cycles_from_fault_to_alert": percentiles(delay),
            "alert_against_first_different_store": {
                "before": sum(v for k, v in lead.items() if k < 0), "same_cycle": lead[0],
                "after": sum(v for k, v in lead.items() if k > 0), "latest_cycles_after": max(lead, default=None)}}


def percentiles(c):
    values = sorted(c.elements())
    return {p: values[min(len(values) - 1, int(q * len(values)))] for p, q in
            (("median", .5), ("p90", .9), ("p99", .99), ("max", 1))} if values else {}


def campaign(a):
    bits = registers()
    results = [one_campaign(bits, p, a.faults, a.seed) for p in ibex.PROGRAMS]

    def version(*cmd):
        return subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines()[0]
    doc = {
        "schema": "fpga-fi-ibex/v1", "data_origin": "simulation",
        "design": {"name": "Ibex with lockstep (SecureIbex)", "repository": ibex.PINS["repository"],
                   "commit": ibex.PINS["commit"], "sources_sha256": sha256(canonical(ibex.PINS["files"]))},
        "tools": {"sv2v": ibex.OT_PINS["sv2v"]["version"], "yosys": version("yosys", "-V"),
                  "gcc": version("riscv64-unknown-elf-gcc", "--version")},
        "harness_sha256": {n: sha256((HERE / n).read_bytes().replace(b"\r\n", b"\n"))
                           for n in ("driver.cpp", "harness.sv", "run.py", "compile.py")},
        "fault_model": "one bit flip in one flip-flop", "flip_flops": len(bits), "results": results}
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")

    def pct(x):
        return f"{x['count']}/{x['of']} = {100 * x['rate']:.2f}% ({100 * x['interval'][0]:.2f}-{100 * x['interval'][1]:.2f}%)"
    for r in results:
        print(f"\n{r['program']}: {r['cycles']} cycles, {r['injected']} faults of {r['fault_space']}")
        for part, v in r["parts"].items():
            print(f"  {part} ({v['flip_flops']} FF): failures {pct(v['failures'])}; without alert "
                  f"{pct(v['failures_without_alert'])}; alert without failure {pct(v['alert_without_failure'])}")
        print("  cycles from fault to alert:", r["cycles_from_fault_to_alert"])
        print("  alert against the first different store:", r["alert_against_first_different_store"])
        for g, v in r["groups"].items():
            print(f"    {g:22}{v['flip_flops']:5} FF {v['injected']:6}  {v['outcomes']}")
        for s in r["failures_without_alert"][:40]:
            print("    no alert:", *s)
    summary = {r["program"]: {p: v["outcomes"] for p, v in r["parts"].items()} for r in results}
    print("\nexpected:", json.dumps(summary, sort_keys=True))
    if a.expect:
        if json.loads(a.expect.read_text(encoding="utf-8")) != summary:
            print("the outcomes differ from the published ones")
            return 1
        print("the outcomes match the published ones")
    return 0


def check(a):
    """Compare with answers worked out without the simulator."""
    bad = []
    bits = registers()
    unread = unused(bits)
    print(f"flip-flops: {len(bits)}, plus {len(unread)} that nothing reads (see crosscheck):",
          dict(Counter(r for r, _ in unread)))
    print("groups:", dict(Counter(group(r) for r, _ in bits)))
    for program in ibex.PROGRAMS:
        info, values = golden(program)
        print(program, info, values[:4])
        if values != expected(program):
            bad.append(f"{program}: results {values}, Python says {expected(program)}")

    info, _ = golden("crc")
    cycles = int(info["cycles"])
    # A flip that stays in the output comparison registers must raise the alert at once.
    compare = [(cycles // 2, r, b) for r, b in bits if r.startswith(SHADOW + "shadow_outputs_q")]
    late = [(f, o) for f, o in zip(compare, inject("crc", compare)) if o[0] in FAILURES or o[2] not in (1, -1)]
    seen = sum(o[1] != 0 for o in inject("crc", compare))
    print(f"comparison register: {len(compare)} bits flipped, {seen} raise the alert in the next cycle")
    if late or seen < len(compare):
        bad.append(f"comparison register: {len(compare) - seen} flips unseen, {late[:3]}")
    # Nothing in the lockstep block may change what the main core does.
    faults, _ = sample([x for x in bits if x[0].startswith(ibex.LOCKSTEP)], info, 4000, a.seed + 3)
    wrong = [f for f, o in zip(faults, inject("crc", faults)) if o[0] in FAILURES or o[3] >= 0]
    print(f"lockstep block: {len(faults)} faults, {len(wrong)} disturb the main core")
    if wrong:
        bad.append(f"a fault in the lockstep block changed the main core: {wrong[:3]}")
    # The shortcut (stop when the outcome is certain) must not change any outcome.
    for program in ibex.PROGRAMS:
        info, _ = golden(program)
        faults, _ = sample(bits, info, 1500, a.seed + 7)
        for f, x, y in zip(faults, inject(program, faults), inject(program, faults, full=True)):
            if outcome(x) != outcome(y) or x[2] != y[2]:
                bad.append(f"{program} {f}: {x} with the shortcut, {y} without")
    print("\n".join(bad[:20]) or "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe = ibex.BUILD / "driver_verilator"
    bits, failed = registers(), False
    for program in ibex.PROGRAMS:
        info, values = golden(program)
        other, other_values = golden(program, exe)
        print(f"{program}: fault-free traces {info['trace']} {other['trace']}")
        failed |= info != other or values != other_values
        faults, _ = sample(bits, info, a.faults, a.seed + 1)
        x, y = inject(program, faults, True), inject(program, faults, True, exe)
        unknown = [f for f, v in zip(faults, y) if v[0] == "unknown"]
        # Verilator does not report end states, so masked faults print as latent there.
        diff = [(f, u, v) for f, u, v in zip(faults, x, y) if v[0] != "unknown"
                and [u[0].replace("masked", "latent"), *u[1:]] != v]
        visible = sum(u[4] != info["trace"] for u in x)
        print(f"  {len(faults)} faults, {visible} change an output or alert, {len(diff)} disagreements, "
              f"{len(unknown)} not reachable", *diff[:5], *unknown[:8], sep="\n  ")
        failed |= bool(diff or unknown) or not visible
    # The dropped flip-flops must have no effect in the original design either.
    info, _ = golden("crc")
    cycles = random.Random(a.seed)
    faults = [(cycles.randrange(int(info["cycles"])), *x) for x in unused(bits)]
    out = inject("crc", faults, True, exe)
    unknown = [f for f, o in zip(faults, out) if o[0] == "unknown"]
    moved = [(f, o) for f, o in zip(faults, out) if o[0] != "unknown" and o[4] != info["trace"]]
    print(f"unread flip-flops: {len(faults)} faults, {len(moved)} change an output or alert, "
          f"{len(unknown)} not reachable", *moved[:5], *unknown[:8], sep="\n  ")
    return int(failed or bool(moved or unknown))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Fault injection on the Ibex processor with lockstep")
    ap.add_argument("cmd", choices=("campaign", "check", "crosscheck"))
    ap.add_argument("--faults", type=int)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--expect", type=Path, help="campaign: fail unless the outcomes equal this file")
    ap.add_argument("--out", type=Path, default=Path("results/ibex.json"))
    args = ap.parse_args()
    if args.faults is None:
        args.faults = 500 if args.cmd == "crosscheck" else 60000
    sys.exit({"campaign": campaign, "check": check, "crosscheck": crosscheck}[args.cmd](args))
