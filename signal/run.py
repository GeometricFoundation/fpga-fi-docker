"""Faults in the processor of a traffic light: build, campaigns, comparison with Verilator (simulated data only).

  python3 ibex/compile.py                        first: the netlist of Ibex
  python3 signal/run.py campaign run 2027        one campaign: run or restart, and the seed
  python3 signal/run.py crosscheck               240 of those runs again in Verilator, from the original sources

A campaign ends with an error if its raw results are not byte for byte those of expected.json.
"""
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
IBEX = HERE.parent / "ibex"
RESULTS = HERE.parent / "results"
FILES = ("main-waiting", "main-working", "shadow-waiting", "shadow-working")
RUNS = 3000


def module(path):
    spec = importlib.util.spec_from_file_location(path.parent.name + "_" + path.stem, path)
    m = importlib.util.module_from_spec(spec)
    sys.path.insert(0, str(path.parent))
    spec.loader.exec_module(m)
    return m


def call(*cmd, **more):
    return subprocess.run([str(c) for c in cmd], check=True, **more)


def build():
    """The gates of Ibex as one object that many threads can use, then the simulator."""
    toroid = module(IBEX / "toroid" / "run.py")
    toroid.OUT.mkdir(parents=True, exist_ok=True)
    toroid.split()
    out = toroid.OUT
    call("g++", "-std=c++17", "-O2", "-w", "-c", out / "gates-mt.cpp", "-o", out / "gates-mt.o")
    call("g++", "-std=c++17", "-O2", "-Wall", f"-I{out}", HERE / "signal.cpp", out / "gates-mt.o", "-lpthread", "-o", out / "signal")
    return out / "signal"


def campaign(mode, seed, simulator):
    folder = RESULTS / f"{mode}-{seed}"
    folder.mkdir(parents=True, exist_ok=True)
    call(simulator, mode, HERE / "signal.bin", RUNS, seed, os.cpu_count() or 2, folder)
    digest = hashlib.sha256(b"".join((folder / (n + ".txt")).read_bytes() for n in FILES)).hexdigest()
    call(sys.executable, HERE / "judge.py", folder, *(["--restart"] if mode == "restart" else []), "--json", RESULTS / f"{mode}-{seed}.json")
    wanted = json.loads((HERE / "expected.json").read_text())[f"{mode}-{seed}"]
    print("SHA-256", digest, "as expected" if digest == wanted else "NOT as expected: " + wanted)
    if digest != wanted:
        raise SystemExit(1)


def crosscheck(simulator):
    """Runs with and without an effect, from both parts and groups, one at a time in Verilator."""
    c = module(IBEX / "compile.py")
    call("verilator", "--cc", "--exe", "--build", "-j", "0", "-O3", "--vpi", "--public-flat-rw", "-Wno-fatal", "-Wno-lint", "-Wno-style",
         "+define+SYNTHESIS", *(f"+incdir+{i}" for i in c.INCLUDES), "--top-module", "ibex_harness",
         "-CFLAGS", "-std=c++17 -w -DUSE_VERILATOR", "-MAKEFLAGS", "-s OPT_FAST=-O1 OPT_SLOW=-O0",
         "--Mdir", c.BUILD / "signal-verilated", "-o", c.BUILD / "signal-verilator", *c.sources(), HERE / "signal.cpp", stdout=subprocess.DEVNULL)
    wrong = total = 0
    for mode in ("run", "restart"):
        folder = RESULTS / "sample" / mode
        folder.mkdir(parents=True, exist_ok=True)
        call(simulator, mode, HERE / "signal.bin", 300, 777, os.cpu_count() or 2, folder, stdout=subprocess.DEVNULL)
        quiet = lambda x: x.split("|")[2].strip() == "-1" and x.split("|")[3].strip() == "-1"
        rows = []
        for n in FILES:
            lines = (folder / (n + ".txt")).read_text().splitlines()
            rows += [x for x in lines if not quiet(x)][:20] + [x for x in lines if quiet(x)][:10]
        n = os.cpu_count() or 2
        jobs = [subprocess.Popen([str(c.BUILD / "signal-verilator"), "replay" if mode == "run" else "replay-restart", str(HERE / "signal.bin")],
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) for _ in range(n)]
        for i, j in enumerate(jobs):
            j.stdin.write("\n".join(x.split("|")[0] for x in rows[i::n]) + "\n")
            j.stdin.close()
        # "same" and "end" only say when the gate-level run was cut short: Verilator never does it.
        plain = lambda x: x.replace(" same", "").replace(" end", "")
        for i, j in enumerate(jobs):
            got = j.stdout.read().splitlines()
            j.wait()
            total += len(rows[i::n])
            wrong += sum(plain(a) != plain(b) for a, b in zip(rows[i::n], got)) + abs(len(got) - len(rows[i::n]))
    print(f"{total - wrong} of {total} runs are identical in the two simulators")
    if wrong:
        raise SystemExit(1)


if __name__ == "__main__":
    if sys.argv[1:2] == ["campaign"] and len(sys.argv) == 4:
        campaign(sys.argv[2], int(sys.argv[3]), build())
    elif sys.argv[1:] == ["crosscheck"]:
        crosscheck(build())
    else:
        raise SystemExit(__doc__)
