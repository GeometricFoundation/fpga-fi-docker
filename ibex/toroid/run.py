"""Two Ibex paths, a torus-shaped restore point and an arbiter, all in gates, with faults (simulated data only).

  python3 ibex/compile.py            first: the programs and the netlist of Ibex
  python3 ibex/toroid/run.py         then: build, compare gates with rules, run without faults and a short campaign
  python3 ibex/toroid/run.py 2560    the same with 2,560 runs per kind of fault and program

It ends with an error if a run gives a wrong result, stops or never ends.
"""
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import programs  # noqa: E402

IBEX = HERE.parent
BUILD = Path(os.environ.get("IBEX_BUILD", IBEX / "build"))
OUT = BUILD / "toroid"
PROGRAMS = ("crc", "matrix", "sort")
KINDS = ("guardian-once guardian-stuck counter-once counter-stuck channel-once channel-stuck deposit-once deposit-stuck output-once "
         "output-stuck cell-once cell-stuck row column bank address lost-writes square two-banks scattered arbiter-once arbiter-stuck "
         "ibex-once ibex-stuck ibex-pair ibex-pair-inside both bank-and-ibex guardian-and-ibex").split()


def split():
    """The gates of Ibex as one object that many threads can use, each with its own wires."""
    t = (BUILD / "gates.h").read_text()
    i = t.index("static W w[")
    head, body = t[:i], t[i:]
    size = re.match(r"static W w\[(\d+)\];", body).group(1)
    body = body[body.index("\n") + 1:]
    body = re.sub(r"ONCE void (part\d+)\((.*?)\) \{", r"NEVER static void \1(\2, W *const w) {", body)
    body = body.replace("ONCE void gates_eval(const W *in, const W *s, W *out) {", "void gates_eval(const W *in, const W *s, W *out) {\nW *const w = work();")
    body = re.sub(r"(part\d+)\(in, s\);", r"\1(in, s, w);", body).replace("ONCE void gates_reset", "void gates_reset")
    body = re.sub(r"ONCE void gates_clock\((.*?)\) \{\nstatic W n\[N_FF\];", r"void gates_clock(\1) {\nW n[N_FF]; W *const w = work();", body)
    if "ONCE" in body or "static W" in body:
        raise SystemExit("gates.h has changed: split() no longer fits")
    flops = re.search(r"N_FF = (\d+)", head).group(1)
    (OUT / "gates-mt.h").write_text(head + "void gates_eval(const W *in, const W *s, W *out); void gates_reset(W *s); void gates_clock(const W *in, W *s, W run);\n")
    (OUT / "gates-mt.cpp").write_text("#include <cstdint>\n#include <cstring>\ntypedef uint64_t W;\n#define NEVER __attribute__((noinline, noclone))\n"
                                      f"enum {{ N_FF = {flops} }};\nstatic W *work() {{ static thread_local W a[{size}]; return a; }}\n" + body)


def wait(jobs):
    out = [(j.communicate()[0], j.returncode) for j in jobs]
    if any(code for _, code in out):
        raise SystemExit("a step failed:\n" + "\n".join(o for o, code in out if code))
    return [o for o, _ in out]


def start(*cmd, **more):
    return subprocess.Popen([str(c) for c in cmd], stdout=subprocess.PIPE, text=True, **more)


def main():
    runs = int(sys.argv[1]) if len(sys.argv) > 1 else 64
    OUT.mkdir(parents=True, exist_ok=True)
    split()
    made = OUT / "programs"
    made.mkdir(exist_ok=True)
    programs.make(made)
    for p in PROGRAMS:
        shutil.copy(BUILD / f"{p}-paths.in", made)
    flags = ["g++", "-std=c++17", "-O2", "-w", f"-I{OUT}", f"-I{HERE}"]
    wait([start(*flags, "-c", OUT / "gates-mt.cpp", "-o", OUT / "gates-mt.o")])
    wait([start(*flags, f"-DPROGRAM={i}", HERE / "ibex-toro.cpp", OUT / "gates-mt.o", "-lpthread", "-o", OUT / f"toroid-{p}") for i, p in enumerate(PROGRAMS, 1)])
    env = dict(os.environ, RETI=str(HERE / "nets"), PROGRAMS=str(made), THREADS=str(max(1, (os.cpu_count() or 3) // 3)))
    for p in PROGRAMS:
        (OUT / p).mkdir(exist_ok=True)
        (OUT / p / "figure.txt").write_text((HERE / "patterns" / f"{p}.txt").read_text())
    everywhere = lambda *a: wait([start(OUT / f"toroid-{p}", *a, cwd=OUT / p, env=env) for p in PROGRAMS])
    texts = everywhere("rules") + everywhere("plain")
    print("\n".join(texts))
    ok = all("0 differ" in x for t in texts[:3] for x in t.splitlines()) and all("wrong 0" in t.splitlines()[0] for t in texts[3:])
    rows = []
    for kind in KINDS:
        for t in everywhere("campaign", kind, runs):
            r = json.loads(t.splitlines()[0])
            rows.append(r)
            ok &= r["right"] == r["runs"]
        print(kind, *(f"{r['program']} {r['right']}/{r['runs']}" for r in rows[-3:]), flush=True)
    (BUILD / "toroid.json").write_text(json.dumps({"simulated": True, "runs": rows}, indent=1) + "\n")
    print("runs", sum(r["runs"] for r in rows), "wrong", sum(r["wrong"] for r in rows), "stopped", sum(r["stopped"] for r in rows), "never end", sum(r["never ends"] for r in rows))
    if not ok:
        raise SystemExit("not as expected")


if __name__ == "__main__":
    main()
