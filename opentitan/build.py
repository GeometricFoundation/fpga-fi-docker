"""Fetch the pinned OpenTitan sources, check their SHA-256 and build the simulators.

  python3 opentitan/build.py            gate-level build (sv2v + Yosys), used by the campaigns
  python3 opentitan/build.py verilator  build from the original sources, for the cross-check
"""
import hashlib
import io
import json
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE / "build"
SRC = BUILD / "src"
INC = SRC / "hw/ip/prim/rtl"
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
    if got != digest:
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
        tool.write_bytes(z.read(next(n for n in z.namelist() if n.endswith("/sv2v"))))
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
    if subprocess.run([str(c) for c in cmd]).returncode:
        raise SystemExit(f"{cmd[0]} failed")


FF = {"$_DFF_P_": None, "$_DFF_PN0_": 0, "$_DFF_PN1_": 1}  # type: reset value
GATES = {
    "$_BUF_": "{A}", "$_NOT_": "~{A}", "$_AND_": "{A} & {B}", "$_OR_": "{A} | {B}", "$_XOR_": "{A} ^ {B}",
    "$_NAND_": "~({A} & {B})", "$_NOR_": "~({A} | {B})", "$_XNOR_": "~({A} ^ {B})",
    "$_ANDNOT_": "{A} & ~{B}", "$_ORNOT_": "{A} | ~{B}", "$_MUX_": "({S} & {B}) | (~{S} & {A})",
}
# Same order as the enums in driver.cpp
INPUTS = [("req_i", 1), ("we_i", 1), ("addr_i", 32), ("wdata_i", 32), ("intr_i", 222)]
OUTPUTS = [("gnt_o", 1), ("rvalid_o", 1), ("err_o", 1), ("intg_err_o", 1), ("irq_o", 1), ("msip_o", 1),
           ("alert_p_o", 1), ("alert_n_o", 1), ("irq_id_o", 8), ("rdata_o", 32)]


def netlist():
    """Translate to Verilog with sv2v and map to simple gates with Yosys.

    Registers whose value is never used are dropped, as synthesis would do;
    no register is merged, retimed or renamed.
    """
    with open(BUILD / "ot_harness.v", "w") as out:
        subprocess.run([str(BUILD / "sv2v"), "-DSYNTHESIS", f"-I{INC}", *sources()], check=True, stdout=out)
    call("yosys", "-q", "-l", BUILD / "yosys.log", "-p",
         f"read_verilog -sv {BUILD}/ot_harness.v; hierarchy -check -top ot_harness; proc; "
         "select -set ffs t:$dff t:$adff t:$dffe t:$adffe t:$aldff t:$sdff t:$dffsr; "
         "select -set regs @ffs %co1:+[Q] w:* %i; setattr -set fi_reg 1 @regs; "
         f"flatten; opt_clean; opt_expr; opt_clean; check -assert; write_json {BUILD}/words.json; "
         "techmap; simplemap; dfflegalize -cell $_DFF_P_ x -cell $_DFF_PN0_ x -cell $_DFF_PN1_ x; "
         f"opt_expr; opt_clean; write_json {BUILD}/ot_harness.json")


def module(name):
    return json.loads((BUILD / name).read_text())["modules"]["ot_harness"]


def flip_flops():
    """Flip-flops of the PLIC counted before the mapping to gates."""
    return sum(len(c["connections"]["Q"]) for n, c in module("words.json")["cells"].items()
               if "Q" in c["connections"] and "u_dut." in n)


def in_order(driver, known):
    """Gate outputs sorted so that every input is computed first."""
    order, done = [], set(known)
    for root in driver:
        stack, path = [(root, False)], set()
        while stack:
            b, ready = stack.pop()
            if ready:
                order.append(b)
                done.add(b)
                path.discard(b)
            elif b not in done:
                if b in path:
                    raise SystemExit("combinational loop")
                if b not in driver:
                    raise SystemExit(f"net {b} has no driver")
                path.add(b)
                stack.append((b, True))
                stack += [(x[0], False) for p, x in driver[b]["connections"].items() if p != "Y" and x[0] not in done]
    return order


def generate():
    """Write the netlist as C++ in which every signal bit is a 64-bit word."""
    mod = module("ot_harness.json")
    ports, cells = mod["ports"], mod["cells"]
    ref = {"0": "(W)0", "1": "~(W)0", "x": "(W)0", "z": "(W)0"}
    ins = [b for name, _ in INPUTS for b in ports[name]["bits"]]
    outs = [b for name, _ in OUTPUTS for b in ports[name]["bits"]]
    if len(ins) != sum(n for _, n in INPUTS) or len(outs) != sum(n for _, n in OUTPUTS):
        raise SystemExit("unexpected port widths")
    ref.update({b: f"in[{i}]" for i, b in enumerate(ins)})
    ffs = sorted(((c["connections"]["Q"][0], c) for c in cells.values() if c["type"] in FF), key=lambda x: x[0])
    ref.update({q: f"s[{i}]" for i, (q, _) in enumerate(ffs)})
    clk, rst = ports["clk_i"]["bits"], ports["rst_ni"]["bits"]
    if any(c["connections"]["C"] != clk or c["connections"].get("R", rst) != rst for _, c in ffs):
        raise SystemExit("unexpected clock or reset")
    ref[rst[0]] = "~(W)0"  # the reset is applied in gates_clock
    driver = {}
    for name, c in cells.items():
        if c["type"] in GATES:
            driver[c["connections"]["Y"][0]] = c
        elif c["type"] not in FF:
            raise SystemExit(f"cell type not supported: {c['type']} ({name})")
    order = in_order(driver, ref)
    ref.update({b: f"w[{i}]" for i, b in enumerate(order)})
    lines = [f"{ref[b]} = " + GATES[driver[b]["type"]].format(
        **{p: ref[x[0]] for p, x in driver[b]["connections"].items()}) + ";" for b in order]

    names = {}  # the register each flip-flop belonged to in the source
    for name, net in sorted(mod["netnames"].items()):
        if "fi_reg" in net["attributes"]:
            for i, b in enumerate(net["bits"]):
                names.setdefault(b, (name, i))
    unnamed = [q for q, _ in ffs if q not in names]
    if unnamed:
        raise SystemExit(f"{len(unnamed)} flip-flops without a register name")

    parts = [lines[i:i + 1000] for i in range(0, len(lines), 1000)]
    data = [ref[c["connections"]["D"][0]] for _, c in ffs]
    text = ["// Generated by build.py from the OpenTitan RV_PLIC netlist. Do not edit.",
            f"enum {{ N_FF = {len(ffs)} }};",
            "static const char *const ff_name[] = {", ",\n".join(json.dumps(names[q][0]) for q, _ in ffs), "};",
            "static const int ff_bit[] = {" + ",".join(str(names[q][1]) for q, _ in ffs) + "};",
            f"static W w[{len(order)}];"]
    for i, p in enumerate(parts):
        text += [f"static void part{i}([[maybe_unused]] const W *in, [[maybe_unused]] const W *s) {{", *p, "}"]
    text += ["static void gates_eval(const W *in, const W *s, W *out) {",
             *(f"part{i}(in, s);" for i in range(len(parts))),
             *(f"out[{i}] = {ref[b]};" for i, b in enumerate(outs)), "}"]
    # The harness holds the reset only at start-up, across whole clock cycles.
    text += ["static void gates_clock([[maybe_unused]] const W *in, W *s, int rst) {", "static W n[N_FF];",
             *(f"n[{i}] = {d};" for i, d in enumerate(data)), "if (!rst) {",
             *(f"n[{i}] = {'~(W)0' if FF[c['type']] else '0'};"
               for i, (_, c) in enumerate(ffs) if FF[c["type"]] is not None),
             "}", "memcpy(s, n, sizeof n);", "}"]
    (BUILD / "gates.h").write_text("\n".join(text) + "\n")
    print(f"{len(order)} gates, {len(ffs)} flip-flops")


def gates():
    netlist()
    generate()
    call("g++", "-std=c++17", "-O2", "-Wall", f"-I{BUILD}", HERE / "driver.cpp", "-o", BUILD / "driver")


def verilator():
    call("verilator", "--cc", "--exe", "--build", "-j", "0", "-O3", "--vpi", "--public-flat-rw",
         "-Wno-fatal", "-Wno-lint", "-Wno-style", "+define+SYNTHESIS", f"+incdir+{INC}",
         "--top-module", "ot_harness", "-CFLAGS", "-std=c++17 -w -DUSE_VERILATOR",
         "-MAKEFLAGS", "-s OPT_FAST=-O1 OPT_SLOW=-O0",
         "--Mdir", BUILD / "verilated", "-o", BUILD / "driver_verilator",
         *sources(), HERE / "driver.cpp")


if __name__ == "__main__":
    BUILD.mkdir(exist_ok=True)
    fetch()
    verilator() if "verilator" in sys.argv[1:] else gates()
