"""Compare the Python model with the Verilog RTL, fault by fault (Icarus Verilog)."""
import shutil
import subprocess
import tempfile
from pathlib import Path

from .campaign import OUTCOMES, Campaign
from .model import PROT_ID

RTL = Path(__file__).resolve().parent.parent / "rtl"


def pack(stim):
    req, claim, comp_v, comp_id, we, addr, data = stim
    return req | claim << 8 | comp_v << 9 | comp_id << 10 | we << 14 | addr << 15 | data << 19


def cosim(protection, fault_model, faults, cycles=256, seed=42):
    """Return (faults compared, list of disagreements)."""
    for tool in ("iverilog", "vvp"):
        if not shutil.which(tool):
            raise SystemExit(f"{tool} not found: install Icarus Verilog")
    camp = Campaign(protection, fault_model, faults, cycles, seed)
    flist, _ = camp.fault_list()
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / "stim.hex").write_text("\n".join(f"{pack(s):07x}" for s in camp.stims) + "\n")
        (d / "faults.txt").write_text("".join(f"{c} {b} {n}\n" for c, b, n in flist))
        subprocess.run(["iverilog", "-g2005", "-o", str(d / "tb"), f"-Ptb_plic.PROT={PROT_ID[protection]}",
                        f"-Ptb_plic.NC={cycles}", str(RTL / "tb_plic.v"), str(RTL / "plic_ft.v")], check=True)
        subprocess.run(["vvp", "tb"], cwd=d, check=True, stdout=subprocess.DEVNULL)
        rtl = [OUTCOMES[int(x)] for x in (d / "out.txt").read_text().split()]
    if len(rtl) != len(flist):
        raise SystemExit(f"RTL returned {len(rtl)} outcomes for {len(flist)} faults")
    bad = [(f, py, r) for f, r in zip(flist, rtl) if (py := camp.inject(*f)) != r]
    return len(flist), bad
