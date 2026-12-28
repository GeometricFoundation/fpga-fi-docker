"""Fetch the pinned Ibex sources, check their SHA-256, build programs and simulators.

  python3 ibex/compile.py            programs and gate-level build (sv2v + Yosys)
  python3 ibex/compile.py verilator  build from the original sources, for the cross-check
  python3 ibex/compile.py fetch      only download what is missing
"""
import hashlib
import io
import json
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "opentitan"))
from build import GATES, PINS as OT_PINS, call, get, in_order  # noqa: E402

BUILD = HERE / "build"
SRC = BUILD / "src"
PINS = json.loads((HERE / "sources.json").read_text(encoding="utf-8"))
RAW = f"https://raw.githubusercontent.com/{PINS['repository']}/{PINS['commit']}/"
INCLUDES = [SRC / "hw/ip/prim/rtl", SRC / "hw/dv/sv/dv_utils"]
PROGRAMS = ("crc", "matrix", "sort")
LOCKSTEP = "u_dut.gen_lockstep."


def fetch():
    for path, digest in PINS["files"].items():
        dest = SRC / path
        if dest.exists() and hashlib.sha256(dest.read_bytes()).hexdigest() == digest:
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(get(RAW + path, digest))
    tool = BUILD / "sv2v"
    if not tool.exists():
        z = zipfile.ZipFile(io.BytesIO(get(OT_PINS["sv2v"]["url"], OT_PINS["sv2v"]["sha256"])))
        tool.write_bytes(z.read(next(n for n in z.namelist() if n.endswith("/sv2v"))))
        tool.chmod(0o755)


def sources():
    """SystemVerilog files, packages first and in dependency order."""
    files = [SRC / p for p in PINS["files"] if p.endswith(".sv")
             and Path(p).name not in ("prim_assert.sv", "prim_flop_macros.sv")]
    order = ["prim_util_pkg", "prim_mubi_pkg", "prim_secded_pkg", "prim_count_pkg", "prim_cipher_pkg",
             "prim_ram_1p_pkg", "ibex_pkg", "ibex_cheriot_pkg"]
    files.sort(key=lambda f: order.index(f.stem) if f.stem in order else len(order))
    return [str(f) for f in files] + [str(HERE / "harness.sv")]


LARGEST = {"crc": 2**32 - 1, "matrix": 65535, "sort": 1000002}  # input allowed


def inputs(program):
    """The inputs of the programs, which main.c and resume.c compute on their own."""
    x, out = {"crc": 1, "matrix": 2, "sort": 3}[program], []
    for _ in range({"crc": 16, "matrix": 72, "sort": 24}[program]):
        x = (x * 1664525 + 1013904223) % 2**32
        out.append(x)
    if program == "matrix":  # one matrix, then the other
        return [v >> 16 for v in out[::2] + out[1::2]]
    return [v % 1000003 for v in out] if program == "sort" else out


def programs():
    for p in PROGRAMS:
        (BUILD / f"{p}-paths.in").write_text("\n".join(map(str, [LARGEST[p], *inputs(p)])) + "\n", encoding="utf-8")
    for p, source, name in [(p, *x) for p in PROGRAMS for x in (
            ("main.c", p), ("resume.c", f"{p}-resume"), ("resume.c", f"{p}-backup"),
            ("paths.c", f"{p}-paths"))]:
        elf, img = BUILD / f"{name}.elf", BUILD / f"{name}.bin"
        call("riscv64-unknown-elf-gcc", "-march=rv32imc_zicsr", "-mabi=ilp32", "-Os", "-Wall", "-ffreestanding",
             "-nostdlib", "-static", "-Wl,--build-id=none", f"-D{p.upper()}", f"-D{name.split('-')[-1].upper()}", "-T", HERE / "programs/link.ld",
             HERE / "programs/start.S", HERE / "programs" / source, "-o", elf)
        call("riscv64-unknown-elf-objcopy", "-O", "binary", elf, img)
        print(name, img.stat().st_size, "bytes")
        if name.endswith("-paths") and img.stat().st_size > 3584:  # must fit in half of the memory, with 512 bytes of stack
            raise SystemExit(f"{name} is too large")


FF = {"$_DFF_P_": None, "$_DFF_PN0_": 0, "$_DFF_PN1_": 1}  # type: reset value
# Same order as the enums in driver.cpp
INPUTS = [("instr_rvalid_i", 1), ("instr_err_i", 1), ("instr_rdata_i", 32),
          ("data_rvalid_i", 1), ("data_err_i", 1), ("data_rdata_i", 32),
          ("instr_flip_i", 39), ("data_flip_i", 39), ("correct_i", 1)]
OUTPUTS = [("instr_req_o", 1), ("data_req_o", 1), ("data_we_o", 1), ("alert_minor_o", 1), ("alert_internal_o", 1),
           ("alert_bus_o", 1), ("data_be_o", 4), ("instr_addr_o", 32), ("data_addr_o", 32), ("data_wdata_o", 32)]


def netlist():
    """Translate to Verilog with sv2v and map to simple gates with Yosys.

    Registers whose value is never used are dropped, as synthesis would do. No
    cells are merged: that would join the main core with its shadow copy.
    """
    with open(BUILD / "ibex_harness.v", "w") as out:
        subprocess.run([str(BUILD / "sv2v"), "-DSYNTHESIS", *(f"-I{i}" for i in INCLUDES), *sources()],
                       check=True, stdout=out)
    call("yosys", "-q", "-l", BUILD / "yosys.log", "-p",
         f"read_verilog -sv -mem2reg {BUILD}/ibex_harness.v; hierarchy -check -top ibex_harness; proc -norom; "
         "select -set ffs t:$dff t:$adff t:$dffe t:$adffe t:$aldff t:$sdff t:$dffsr; "
         "select -set regs @ffs %co1:+[Q] w:* %i; setattr -set fi_reg 1 @regs; "
         f"flatten; opt_clean; opt_expr; opt_clean; check -assert; write_json {BUILD}/words.json; "
         "techmap; simplemap; dfflegalize -cell $_DFF_P_ x -cell $_DFF_PN0_ x -cell $_DFF_PN1_ x; "
         f"opt_expr; opt_clean; write_json {BUILD}/ibex_harness.json")


def module(name):
    return json.loads((BUILD / name).read_text())["modules"]["ibex_harness"]


def register_names(mod):
    """{net: (register in the source, bit)}"""
    names = {}
    for name, net in sorted(mod["netnames"].items()):
        if "fi_reg" in net["attributes"]:
            for i, b in enumerate(net["bits"]):
                names.setdefault(b, (name, i))
    return names


def flip_flops():
    """{(register, bit)} of Ibex before the mapping to gates."""
    mod = module("words.json")
    names = register_names(mod)
    return {names[b] for n, c in mod["cells"].items() if "Q" in c["connections"] and "u_dut." in n
            for b in c["connections"]["Q"]}


def generate():
    """Write the netlist as C++ in which every signal bit is a 64-bit word."""
    mod = module("ibex_harness.json")
    ports, cells = mod["ports"], mod["cells"]
    ref = {"0": "(W)0", "1": "~(W)0", "x": "(W)0", "z": "(W)0"}
    ins = [b for name, _ in INPUTS for b in ports[name]["bits"]]
    outs = [b for name, _ in OUTPUTS for b in ports[name]["bits"]]
    if len(ins) != sum(n for _, n in INPUTS) or len(outs) != sum(n for _, n in OUTPUTS):
        raise SystemExit("unexpected port widths")
    ref.update({b: f"in[{i}]" for i, b in enumerate(ins)})

    names = register_names(mod)  # the register each flip-flop belonged to in the source
    ffs = [(c["connections"]["Q"][0], c) for c in cells.values() if c["type"] in FF]
    unnamed = [q for q, _ in ffs if q not in names]
    if unnamed:
        raise SystemExit(f"{len(unnamed)} flip-flops without a register name")
    # The main core first: the driver compares the two parts separately.
    ffs.sort(key=lambda x: (names[x[0]][0].startswith(LOCKSTEP), x[0]))
    n_main = sum(not names[q][0].startswith(LOCKSTEP) for q, _ in ffs)
    index = {q: i for i, (q, _) in enumerate(ffs)}
    ref.update({q: f"s[{i}]" for q, i in index.items()})

    clk, rst = ports["clk_i"]["bits"], ports["rst_ni"]["bits"]
    by_q, local = dict(ffs), {}  # flip-flops reset by another flip-flop: the shadow core
    for i, (_, c) in enumerate(ffs):
        r = c["connections"].get("R", rst)
        if c["connections"]["C"] != clk:
            raise SystemExit("unexpected clock")
        if r != rst:
            if r[0] not in by_q or by_q[r[0]]["connections"].get("R") != rst:
                raise SystemExit("unexpected reset")
            local[i] = index[r[0]]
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

    parts = [lines[i:i + 1000] for i in range(0, len(lines), 1000)]
    data = [ref[c["connections"]["D"][0]] for _, c in ffs]
    value = [FF[c["type"]] for _, c in ffs]
    text = ["// Generated by compile.py from the Ibex netlist. Do not edit.",
            f"enum {{ N_FF = {len(ffs)}, N_MAIN = {n_main} }};",
            "#define ONCE __attribute__((noinline, noclone)) static  // one copy only: they are huge",
            "static const char *const ff_name[] = {", ",\n".join(json.dumps(names[q][0]) for q, _ in ffs), "};",
            "static const int ff_bit[] = {" + ",".join(str(names[q][1]) for q, _ in ffs) + "};",
            f"static W w[{len(order)}];"]
    for i, p in enumerate(parts):
        text += [f"ONCE void part{i}([[maybe_unused]] const W *in, [[maybe_unused]] const W *s) {{", *p, "}"]
    text += ["ONCE void gates_eval(const W *in, const W *s, W *out) {",
             *(f"part{i}(in, s);" for i in range(len(parts))),
             *(f"out[{i}] = {ref[b]};" for i, b in enumerate(outs)), "}"]
    # A reset that comes from a flip-flop acts as soon as that flip-flop changes.
    text += ["ONCE void gates_reset(W *s) {",
             *(f"s[{i}] = " + (f"s[{i}] | ~s[{r}];" if value[i] else f"s[{i}] & s[{r}];") for i, r in local.items()),
             "}"]
    # The reset is held across whole clock cycles. Bit l of run is 0 while run l is in reset.
    text += ["ONCE void gates_clock([[maybe_unused]] const W *in, W *s, W run) {", "static W n[N_FF];",
             *(f"n[{i}] = " + (d if i not in local else f"(({d}) | ~s[{local[i]}])" if value[i]
                               else f"(({d}) & s[{local[i]}])") + ";" for i, d in enumerate(data)),
             "if (~run) {",
             *(f"n[{i}] {'|= ~run' if v else '&= run'};" for i, v in enumerate(value) if v is not None and i not in local),
             "}", "memcpy(s, n, sizeof n);", "gates_reset(s);", "}"]
    (BUILD / "gates.h").write_text("\n".join(text) + "\n")
    print(f"{len(order)} gates, {len(ffs)} flip-flops, {n_main} outside the lockstep block, "
          f"{len(local)} with the shadow reset")


def gates():
    programs()
    netlist()
    generate()
    call("g++", "-std=c++17", "-O2", "-Wall", f"-I{BUILD}", HERE / "driver.cpp", "-o", BUILD / "driver")


def verilator():
    call("verilator", "--cc", "--exe", "--build", "-j", "0", "-O3", "--vpi", "--public-flat-rw",
         "-Wno-fatal", "-Wno-lint", "-Wno-style", "+define+SYNTHESIS", *(f"+incdir+{i}" for i in INCLUDES),
         "--top-module", "ibex_harness", "-CFLAGS", "-std=c++17 -w -DUSE_VERILATOR",
         "-MAKEFLAGS", "-s OPT_FAST=-O1 OPT_SLOW=-O0",
         "--Mdir", BUILD / "verilated", "-o", BUILD / "driver_verilator",
         *sources(), HERE / "driver.cpp")


if __name__ == "__main__":
    BUILD.mkdir(exist_ok=True)
    fetch()
    if "fetch" not in sys.argv[1:]:
        verilator() if "verilator" in sys.argv[1:] else gates()
