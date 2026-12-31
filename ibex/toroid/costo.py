"""Cost of a module in gate equivalents, mapped to a richer set of gates. Usage: costo.py module [chparam text]"""
import subprocess, sys, re
GE = {"NOT": .67, "AND": 1.33, "OR": 1.33, "ANDNOT": 1.33, "ORNOT": 1.33, "NAND": 1, "NOR": 1, "XOR": 2.33, "XNOR": 2.33, "MUX": 2.33, "NMUX": 2.0, "AOI3": 1.33, "OAI3": 1.33, "AOI4": 1.67, "OAI4": 1.67, "DFF_P": 5.67, "DFFE_PP": 7.3, "SDFF_PP0": 6.3, "SDFFE_PP0P": 8, "SDFFCE_PP0P": 8, "SDFF_PN1": 6.3}
def cost(m, par="", split=False):
    f = f"c_{m}{abs(hash(par)) % 999}"
    open(f + ".ys", "w").write(f"read_verilog toro.v mul.v\n{par}\nhierarchy -check -top {m}\nproc\n{'' if split else 'flatten'}\nopt -full\ntechmap\nopt -full\nabc -g cmos4,XOR,XNOR,MUX,AND,OR,ANDNOT,ORNOT\nopt_clean -purge\ntee -o {f}.st stat\n")
    r = subprocess.run(["yosys", "-q", f + ".ys"], capture_output=True, text=True)
    if r.returncode: print(r.stderr[:500])
    t = 0; s = open(f + ".st").read().split("=== ")[-1]
    for n, k in [(a, b) for a, b in re.findall(r"(\d+)\s+(?:[\d.]+\s+)?\$_(\w+)_", s)]:
        t += int(n) * (GE[k] if k in GE else 8 if "CE" in k or "FFE" in k and "S" in k else 6.3)
    return t, s
if __name__ == "__main__":
    t, s = cost(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ""); print(sys.argv[1], round(t), "GE"); print(" ".join(s.split())[:900])

