"""Fetch the pinned OpenTitan sources, check their SHA-256 and build the simulators.

  python3 opentitan/build.py            CXXRTL build (sv2v + Yosys)
  python3 opentitan/build.py verilator  Verilator build, for the cross-check
"""
import hashlib
import io
import json
import re
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE / "build"
SRC = BUILD / "src"
PINS = json.loads((HERE / "sources.json").read_text(encoding="utf-8"))
RAW = f"https://raw.githubusercontent.com/{PINS['repository']}/{PINS['commit']}/"


def get(url, digest):
    for wait in (2, 5, 15, 30, None):
        try:
            with urllib.request.urlopen(url, timeout=60) as r:
                data = r.read()
            break
        except OSError as e:  # busy server: try again, then give up
            if wait is None:
                raise SystemExit(f"{url}: {e}")
            time.sleep(wait)
    got = hashlib.sha256(data).hexdigest()
    if not digest:
        print("no pinned SHA-256:", url, got)
    elif got != digest:
        raise SystemExit(f"{url}: SHA-256 is {got}, expected {digest}")
    return data


def fetch():
    for path, digest in PINS["files"].items():
        dest = SRC / path
        if dest.exists() and hashlib.sha256(dest.read_bytes()).hexdigest() == digest:
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(get(RAW + path, digest))
    tool = BUILD / "sv2v"
    if not tool.exists():
        z = zipfile.ZipFile(io.BytesIO(get(PINS["sv2v"]["url"], PINS["sv2v"]["sha256"])))
        name = next(n for n in z.namelist() if n.endswith("/sv2v"))
        tool.write_bytes(z.read(name))
        tool.chmod(0o755)


def sources():
    """SystemVerilog files, packages first and in dependency order."""
    files = [SRC / p for p in PINS["files"] if p.endswith(".sv")
             and Path(p).name not in ("prim_assert.sv", "prim_flop_macros.sv")]
    order = ["prim_util_pkg", "prim_mubi_pkg", "prim_secded_pkg", "top_pkg", "tlul_pkg",
             "prim_alert_pkg", "prim_subreg_pkg", "rv_plic_reg_pkg"]
    files.sort(key=lambda f: order.index(f.stem) if f.stem in order else len(order))
    return [str(f) for f in files] + [str(HERE / "harness.sv")]


def call(*cmd):
    print("+", " ".join(str(c) for c in cmd)[:300], flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


INC = SRC / "hw/ip/prim/rtl"


def cxxrtl():
    with open(BUILD / "ot_harness.v", "w") as out:
        subprocess.run([str(BUILD / "sv2v"), "-DSYNTHESIS", f"-I{INC}", *sources()], check=True, stdout=out)
    # Registers whose value is never used are dropped, as synthesis would do.
    call("yosys", "-q", "-l", BUILD / "yosys.log", "-p",
         f"read_verilog -sv {BUILD}/ot_harness.v; hierarchy -check -top ot_harness; proc; flatten; "
         f"opt_clean; opt_expr; opt_clean; check -assert; write_json {BUILD}/ot_harness.json; "
         f"write_cxxrtl -g2 {BUILD}/ot_harness.cc")
    header = next(Path("/usr/share/yosys/include").rglob("cxxrtl.h"))
    include = header.parents[2] if header.parent.name == "cxxrtl" else header.parent
    call("g++", "-std=c++17", "-O1", "-w", f"-I{include}", f"-I{include / 'backends/cxxrtl/runtime'}",
         f"-I{BUILD}", HERE / "driver.cpp", "-o", BUILD / "driver")


def verilator():
    call("verilator", "--cc", "--exe", "--build", "-j", "0", "-O3", "--vpi", "--public-flat-rw",
         "-Wno-fatal", "-Wno-lint", "-Wno-style", "+define+SYNTHESIS", f"+incdir+{INC}",
         "--top-module", "ot_harness", "-CFLAGS", "-std=c++17 -O2 -w -DUSE_VERILATOR",
         "--Mdir", BUILD / "verilated", "-o", BUILD / "driver_verilator",
         *sources(), HERE / "driver.cpp")


def register_bits():
    """Flip-flops under u_dut from the netlist: {register name: set of bits}."""
    mod = json.loads((BUILD / "ot_harness.json").read_text())["modules"]["ot_harness"]
    where = {}
    q = {b for c in mod["cells"].values() if re.fullmatch(r"\$_?.*ff.*", c["type"])
         for b in c["connections"]["Q"] if isinstance(b, int)}
    for name, net in mod["netnames"].items():
        for i, b in enumerate(net["bits"]):
            if b in q:
                where.setdefault(b, []).append((name, i))
    return q, where


if __name__ == "__main__":
    BUILD.mkdir(exist_ok=True)
    fetch()
    verilator() if "verilator" in sys.argv[1:] else cxxrtl()
