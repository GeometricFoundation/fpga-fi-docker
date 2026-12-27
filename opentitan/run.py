"""Fault injection campaigns on the OpenTitan RV_PLIC (simulated data).

  python3 opentitan/run.py campaign [--faults 200000]   both firmware versions
  python3 opentitan/run.py check                       checks with known answers
  python3 opentitan/run.py crosscheck [--faults 300]   gate netlist against Verilator
"""
import argparse
import json
import os
import random
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
import build  # noqa: E402
from fi_sim.campaign import canonical, sha256  # noqa: E402
from fi_sim.stats import wilson  # noqa: E402

DRIVER = HERE / "build" / "driver"
FAILURES = ("lost", "spurious", "hang")
GROUPS = (("priority", "u_dut.u_reg.u_prio_"), ("enable", "u_dut.u_reg.u_ie0_"),
          ("threshold", "u_dut.u_reg.u_threshold0"), ("software interrupt", "u_dut.u_reg.u_msip0"),
          ("pending, read-only copy", "u_dut.u_reg.u_ip_"), ("gateway", "u_dut.u_gateway."),
          ("input synchroniser", "u_dut.u_prim_flop_2sync."), ("target output", "u_dut.gen_target"),
          ("alert sender", "u_dut.gen_alert_tx"), ("bus interface", "u_dut.u_reg."))


def group(reg):
    return next((g for g, prefix in GROUPS if reg.startswith(prefix)), "other")


def driver(*args, stdin="", exe=DRIVER):
    p = subprocess.run([str(exe), *map(str, args)], input=stdin, capture_output=True, text=True)
    if p.returncode:
        raise SystemExit(f"driver failed: {p.stderr or p.stdout}")
    return p.stdout.splitlines()


def registers(seed):
    """[(name, bit)] for every flip-flop of the PLIC."""
    return sorted((n, int(b)) for n, b in map(str.split, driver("list", 0, seed)))


def inject(refresh, seed, faults, full=False, exe=DRIVER):
    """Outcome of each (cycle, register, bit), in order, using every CPU."""
    n = os.cpu_count() or 1
    size = max(1, -(-len(faults) // n))
    order = sorted(range(len(faults)), key=lambda i: faults[i][0])  # runs of a batch start together
    parts = [[faults[i] for i in order[k:k + size]] for k in range(0, len(faults), size)]

    def job(part):
        text = "".join(f"{c} {r} {b}\n" for c, r, b in part)
        return driver("run", refresh, seed, *(["full"] if full else []), stdin=text, exe=exe)
    with ThreadPoolExecutor(n) as ex:
        out = [line.split() for part in ex.map(job, parts) for line in part]
    if len(out) != len(faults):
        raise SystemExit("driver returned an unexpected number of results")
    result = [None] * len(faults)
    for i, line in zip(order, out):
        result[i] = line
    return result


def golden(refresh, seed, exe=DRIVER):
    lines = driver("events", refresh, seed, exe=exe)
    head = lines[0].split()
    info = dict(zip(head[::2], head[1::2]))
    return info, [tuple(map(int, x.split()[1:])) for x in lines if x.startswith("event")]


def sample(bits, info, n, seed):
    start, traffic = int(info["start"]), int(info["traffic"])
    space = len(bits) * traffic
    picks = random.Random(seed).sample(range(space), min(n, space)) if n else range(space)
    return [(start + i // len(bits), *bits[i % len(bits)]) for i in picks], space


def campaign(a):
    bits = registers(a.seed)
    results = []
    for refresh in (0, 1):
        info, events = golden(refresh, a.seed)
        faults, space = sample(bits, info, a.faults, a.seed)
        out = inject(refresh, a.seed, faults)
        table = {}
        for (_, reg, _), o in zip(faults, out):
            table.setdefault(group(reg), Counter())[(o[3], o[4] == "1")] += 1
        total = sum(table.values(), Counter())

        def row(c):
            n = sum(c.values())
            silent = sum(c[(k, False)] for k in FAILURES)
            return {"injected": n, "silent_failures": silent,
                    "detected_failures": sum(c[(k, True)] for k in FAILURES),
                    "outcomes": {f"{k}{'+alarm' if al else ''}": v for (k, al), v in sorted(c.items())}}
        r = row(total)
        lo, hi = wilson(r["silent_failures"], r["injected"], 0.95, space)
        size = Counter(group(reg) for reg, _ in bits)
        results.append({
            "firmware": "refresh" if refresh else "baseline",
            "fault_space": space, "events": len(events), "fault_free_trace": info["trace"], **r,
            "silent_failure_rate": round(r["silent_failures"] / r["injected"], 6),
            "silent_failure_interval": [round(lo, 6), round(hi, 6)],
            "groups": {g: {"flip_flops": size[g], **row(table[g])} for g, _ in GROUPS if g in table}
                      | ({"other": {"flip_flops": size["other"], **row(table["other"])}} if "other" in table else {}),
        })
    doc = {
        "schema": "fpga-fi-opentitan/v1", "data_origin": "simulation",
        "design": {"name": "OpenTitan RV_PLIC, Earl Grey configuration", "repository": build.PINS["repository"],
                   "commit": build.PINS["commit"], "sources_sha256": sha256(canonical(build.PINS["files"]))},
        "tools": {"sv2v": build.PINS["sv2v"]["version"],
                  "yosys": subprocess.run(["yosys", "-V"], capture_output=True, text=True).stdout.strip()},
        "harness_sha256": {n: sha256((HERE / n).read_bytes().replace(b"\r\n", b"\n"))
                           for n in ("driver.cpp", "harness.sv", "run.py", "build.py")},
        "fault_model": "one bit flip in one flip-flop", "flip_flops": len(bits), "seed": a.seed, "results": results}
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    for r in results:
        lo, hi = r["silent_failure_interval"]
        print(f"\n{r['firmware']}: {r['injected']} faults, {r['silent_failures']} silent failures "
              f"({100 * r['silent_failure_rate']:.2f}%, interval {100 * lo:.2f}-{100 * hi:.2f}%), {r['outcomes']}")
        for g, v in r["groups"].items():
            print(f"  {g:26}{v['flip_flops']:5} FF {v['injected']:6} faults {v['silent_failures']:5} silent  {v['outcomes']}")


def check(a):
    """Compare with answers worked out without the simulator."""
    bad = []
    bits = registers(a.seed)
    count = build.flip_flops()
    print(f"flip-flops: Yosys {count}, driver {len(bits)}")
    if count != len(bits):
        bad.append("the driver does not reach every flip-flop")
    names = sorted({r for r, _ in bits})
    print("groups:", dict(Counter(group(r) for r, _ in bits)))
    print("other:", [n for n in names if group(n) == "other"][:20])
    info, events = golden(0, a.seed)
    print("fault-free run:", info)
    start = int(info["start"])
    used = {s for _, s in events}

    def ie(src):
        return next(r for r in names if r.startswith(f"u_dut.u_reg.u_ie0_{src // 32}_e_{src}."))
    faults, expected = [], []
    for s in sorted(used)[:12]:
        first = min(c for c, x in events if x == s)
        # Disabling a source before its first request must lose it; firmware refresh must repair it.
        faults.append((start, ie(s), 0)); expected.append("lost" if first > start + 5 else None)
    for i, (f, o, e) in enumerate(zip(faults, inject(0, a.seed, faults), expected)):
        if e and o[3] != e:
            bad.append(f"{f}: expected {e}, got {o[3]}")
    err = next(r for r in names if r.startswith("u_dut.u_reg.err_q"))
    msip = next(r for r in names if r.startswith("u_dut.u_reg.u_msip0"))
    o = inject(0, a.seed, [(start + 100, err, 0), (start + 100, msip, 0)])
    print("integrity latch:", o[0], " software interrupt:", o[1])
    if o[0][4] != "1":
        bad.append("the integrity latch does not raise the alert")
    if o[1][3] != "spurious":
        bad.append("a flipped software interrupt is not reported")
    # The shortcut (stop when back on the fault-free state) must not change any outcome.
    faults, _ = sample(bits, info, 4000, a.seed + 7)
    for f, x, y in zip(faults, inject(0, a.seed, faults), inject(0, a.seed, faults, full=True)):
        if x[3:5] != y[3:5]:
            bad.append(f"{f}: {x[3:5]} with the shortcut, {y[3:5]} without")
    print("\n".join(bad[:20]) or "all checks passed")
    return int(bool(bad))


def crosscheck(a):
    exe = HERE / "build" / "driver_verilator"
    bits, failed = registers(a.seed), False
    for refresh in (0, 1):
        info, _ = golden(refresh, a.seed)
        other, _ = golden(refresh, a.seed, exe)
        print("fault-free traces:", info["trace"], other["trace"])
        failed |= info != other
        faults, _ = sample(bits, info, a.faults, a.seed + 1 + refresh)
        x = inject(refresh, a.seed, faults, True)
        y = inject(refresh, a.seed, faults, True, exe)
        unknown = [f for f, v in zip(faults, y) if v[3] == "unknown"]
        # Verilator does not report end states, so latent faults print as masked there.
        diff = [(f, u[3:], v[3:]) for f, u, v in zip(faults, x, y) if v[3] != "unknown"
                and (u[3].replace("latent", "masked"), *u[4:]) != tuple(v[3:])]
        print(f"refresh={refresh}: {len(faults)} faults, {len(diff)} disagreements, {len(unknown)} not reachable",
              *diff[:5], *unknown[:5], sep="\n  ")
        failed |= bool(diff) or len(unknown) > len(faults) // 20
    return int(failed)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="Fault injection on the OpenTitan RV_PLIC")
    ap.add_argument("cmd", choices=("campaign", "check", "crosscheck"))
    ap.add_argument("--faults", type=int)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--out", type=Path, default=Path("results/opentitan.json"))
    args = ap.parse_args()
    if args.faults is None:
        args.faults = 300 if args.cmd == "crosscheck" else 200000
    sys.exit({"campaign": campaign, "check": check, "crosscheck": crosscheck}[args.cmd](args))
