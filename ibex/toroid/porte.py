"""Lint and turn the four circuits into gates: AND, OR, XOR, NOT and flip-flops, for the three programs."""
import os, subprocess, sys
env = dict(os.environ, VERILATOR_ROOT="C:/msys64/ucrt64/share/verilator")
r = subprocess.run(["C:/msys64/ucrt64/bin/verilator_bin.exe", "--lint-only", "-Wno-fatal", "-Wno-WIDTH", "-Wno-WIDTHTRUNC", "-Wno-WIDTHEXPAND", "-Wno-UNUSED", "-Wno-UNUSEDSIGNAL", "-Wno-DECLFILENAME", "-Wno-MULTITOP", "toro.v", "mul.v"], env=env, capture_output=True, text=True)
print("lint:", (r.stderr or "clean")[:4000]); jobs = []
SIZE = {1: (4, 20, 16, 1), 2: (36, 108, 72, 6), 3: (24, 48, 24, 24)}
for m, progs in (("custode", (0, 9)), ("canale", (0,)), ("sportello", (1, 2, 3)), ("deposito", (1, 2, 3))):
    for q in progs:
        name = m + ("P" if q == 9 else str(q) if q else ""); par = "chparam -set TORO 0 custode\n" if q == 9 else ""
        if m == "sportello": par = "chparam -set OUT %d -set HELD %d -set INS %d -set EACH %d sportello\n" % SIZE[q]
        if m == "deposito": par = "chparam -set OUT %d deposito\n" % SIZE[q][0]
        open(name + ".ys", "w").write(f"read_verilog toro.v mul.v\n{par}hierarchy -check -top {m}\nrename -top {m}\nproc\nflatten -noscopeinfo\nopt -full\ntechmap\nsimplemap\ndfflegalize -cell $_DFF_P_ x\nopt -full -nodffe -nosdff\ntechmap\nsimplemap\nabc -g AND,OR,XOR\n" + ("setattr -unset keep_hierarchy sportello/c:*\nflatten -noscopeinfo\n" if m == "sportello" else "") + f"opt_clean -purge\nsetundef -zero\nwrite_json {name}.json\nstat\n")
        jobs.append((name, subprocess.Popen(["yosys", "-q", "-l", name + ".log", name + ".ys"], stderr=open(name + ".err", "w"))))
for name, j in jobs:
    j.wait(); e = open(name + ".err").read().strip(); log = open(name + ".log").read().split("=== ")[-1]
    print("==", name, e[:600], " | ".join(x.strip() for x in log.splitlines() if "$_" in x or "cells" in x))
