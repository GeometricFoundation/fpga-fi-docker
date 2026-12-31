"""The programs of the two paths: no register of the processor is used by both, apart from the stack pointer and the return address."""
import re
import subprocess
import sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
COMMON = HERE.parent / "programs"  # start.S and link.ld
f = HERE / "programs/paths.c"
FIRST = [8, 9, *range(10, 18)]; TWIN = [5, 6, 7, *range(18, 32)]
def make(out):
    for p in ("crc", "matrix", "sort"):
        o = []
        for part, mine in (("FIRST_PART", FIRST), ("TWIN_PART", TWIN)):
            o.append(str(out / f"{p}-{part}.o"))
            subprocess.run(["riscv64-unknown-elf-gcc", "-c", "-march=rv32imc_zicsr", "-mabi=ilp32", "-Os", "-Wall", "-Wno-unused", "-Wno-dangling-else", "-ffreestanding", f"-D{p.upper()}", f"-D{part}",
                            *(f"-ffixed-x{i}" for i in range(5, 32) if i not in mine), str(f), "-o", o[-1]], check=True)
        e = out / f"{p}-paths.elf"
        subprocess.run(["riscv64-unknown-elf-gcc", "-march=rv32imc_zicsr", "-mabi=ilp32", "-nostdlib", "-static", "-Wl,--build-id=none", "-Wl,--no-warn-rwx-segments", "-T", str(COMMON / "link.ld"), str(COMMON / "start.S"), *o, "-o", str(e)], check=True)
        subprocess.run(["riscv64-unknown-elf-objcopy", "-O", "binary", str(e), str(e.with_suffix(".bin"))], check=True); size = e.with_suffix(".bin").stat().st_size
        d = subprocess.run(["riscv64-unknown-elf-objdump", "-d", "--no-show-raw-insn", str(e)], capture_output=True, text=True, check=True).stdout; used = {}
        for name, body in re.findall(r"<(first|twin)>:\n(.*?)(?:\n\n|\Z)", d, re.S): used[name] = set(re.findall(r"\b(a[0-7]|s1[01]|s[0-9]|t[0-6]|gp|tp)\b", body))
        print(p, size, "first", sorted(used["first"]), "twin", sorted(used["twin"]), "both", sorted(used["first"] & used["twin"]))
        if size > 3584 or used["first"] & used["twin"]: raise SystemExit("too large, or registers in common")

if __name__ == "__main__":
    make(Path(sys.argv[1]).resolve())
