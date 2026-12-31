"""The same system in a second simulator: Ibex from its original SystemVerilog and, next to the gates of toro.v, the same circuits from their own source, both by Verilator. Usage: verilator-trio.py"""
import os, subprocess, sys
from pathlib import Path
U = Path(__file__).resolve().parent; B = U.parent; root = Path("C:/msys64/ucrt64/share/verilator"); out = B / "ibex/build/verilated"; p = lambda x: str(x).replace("\\", "/")
SIZE = {1: (4, 20, 16, 1), 2: (36, 108, 72, 6), 3: (24, 48, 24, 24)}; NAME = ("crc", "matrix", "sort"); env = dict(os.environ, VERILATOR_ROOT=p(root)); jobs = []
D = ["-DPLI_DLLISPEC=", "-DPLI_DLLESPEC="]; flags = ["g++", "-std=c++17", "-w", *D]
mods = [("custode", "custode", []), ("canale", "canale", [])] + [(f"sportello{i}", "sportello", [f"-GOUT={o}", f"-GHELD={h}", f"-GINS={n}", f"-GEACH={e}"]) for i, (o, h, n, e) in SIZE.items()] + [(f"deposito{i}", "deposito", [f"-GOUT={o}"]) for i, (o, h, n, e) in SIZE.items()]
for net, top, par in mods:
    (U / 'vl' / net).mkdir(parents=True, exist_ok=True)
    jobs.append(subprocess.Popen(["C:/msys64/ucrt64/bin/verilator_bin.exe", "--cc", "-O3", "-Wno-fatal", "-Wno-lint", "-Wno-style", "--top-module", top, "--prefix", "V" + net, "--Mdir", p(U / "vl" / net), *par, p(U / "toro.v"), p(U / "mul.v")], env=env, stdout=subprocess.DEVNULL, stderr=open(U / "vl" / (net + ".err"), "w")))
print("verilated", [j.wait() for j in jobs])
def ports(net):
    L = (U / f"{net}.net").read_text().split("\n"); n, q, r, g = map(int, L[0].split()); t = " ".join(L[1 + g + r:]).split(); k = 0; res = []
    while k < len(t): c = int(t[k + 1]); ids = list(map(int, t[k + 2:k + 2 + c])); res.append((t[k], c, ids)); k += 2 + c
    return res, q
def shadow(net, kind):
    res, q = ports(net); a = z = ""
    for name, w, ids in res:
        if name == "clk": continue
        get = lambda f, m: f"[&] {{ uint64_t x = 0; for (int i = 0; i < {m}; i++) x |= uint64_t(m.v[P[{f} + i]] & 1) << i; return x; }}()"
        body = ""; is_in = all(2 <= i < 2 + q for i in ids) and name not in OUTS
        pre = f"{{ static const std::vector<int> &P = m.r->at(\"{name}\"); "
        if w <= 64: body = f"t->{name} = {get(0, w)};" if is_in else f"bad += uint64_t(t->{name}) != {get(0, w)};"
        else:
            for k in range((w + 31) // 32): m_ = min(32, w - 32 * k); body += f"t->{name}[{k}] = {get(32 * k, m_)};" if is_in else f"bad += t->{name}[{k}] != {get(32 * k, m_)};"
        if is_in: a += "    " + pre + body + " }\n"
        else: z += "    " + pre + body + " }\n"
    clock = "" if kind == "canale" else "t->clk = 1; t->eval();"
    return f"struct Ombra_{kind} {{ V{net} *t = nullptr; void start() {{ delete t; t = new V{net}; {'' if kind == 'canale' else 't->clk = 0; '}t->eval(); }}\n  void step(const Motore &m) {{ if (m.hits.size()) return; int bad = 0; {'' if kind == 'canale' else 't->clk = 0;'}\n{a}    t->eval();\n{z}    shadow_steps++; if (bad) shadow_bad++; {clock} }} }};\n"
import re
src = (U / "toro.v").read_text(encoding="utf-8"); OUTS = set()
for i, n in enumerate(NAME, 1):
    h = "#pragma once\nstatic long shadow_steps = 0, shadow_bad = 0;\n"; body = ""
    for net, kind in (("custode", "custode"), ("canale", "canale"), (f"sportello{i}", "sportello"), (f"deposito{i}", "deposito")):
        m = re.search(rf"module {kind}\b(.*?)\);", src, re.S).group(1); OUTS = set()
        for part in re.split(r"\b(?=input\b|output\b)", m):
            if part.startswith("output"): OUTS |= set(re.findall(r"[A-Za-z_]\w*", re.sub(r"\[[^\]]*\]|output|wire|reg", " ", part)))
        h += f'#include "vl/{net}/V{net}.h"\n'; body += shadow(net, kind)
    (U / f"ombre{i}.h").write_text(h + body)
inc = [f"-I{p(x)}" for x in (out, root / "include", root / "include/vltstd", U, B, B / "ibex/build")]; objs = {}; jobs = []
for net, _, _ in mods:
    objs[net] = []
    for f in (U / "vl" / net).glob("*.cpp"): o = f.with_suffix(".o"); objs[net].append(p(o)); jobs.append(subprocess.Popen([*flags, "-O1", f"-I{p(U / 'vl' / net)}", *inc, "-c", p(f), "-o", p(o)]))
for i, n in enumerate(NAME, 1): jobs.append(subprocess.Popen([*flags, "-O2", "-march=native", "-DUSE_VERILATOR", f"-DPROGRAM={i}", *inc, "-c", p(U / "ibex-toro.cpp"), "-o", p(U / f"v-{n}.o")]))
print("compiled", [j.wait() for j in jobs]); common = [p(o) for o in out.glob("*.o")]
for i, n in enumerate(NAME, 1): print(n, subprocess.run(["g++", p(U / f"v-{n}.o"), *objs["custode"], *objs["canale"], *objs[f"sportello{i}"], *objs[f"deposito{i}"], *common, "-o", p(U / f"verilator-{n}.exe"), "-lpsapi"]).returncode)
