"""Command line: python -m fi_sim <command> --help"""
import argparse
import json
import sys
from pathlib import Path

from . import receipt
from .campaign import Campaign
from .cosim import cosim
from .model import PROTECTIONS
from .stats import sample_size


def save(path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, indent=2) + "\n", encoding="utf-8")


def load(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def show(r):
    c, o = r["config"], r["outcomes"]
    lo, hi = r["silent_failure_interval"]
    cov = r["detection_coverage"]
    print(f"{c['protection']:9}{c['fault_model']:6}{r['injected']:7} faults  "
          f"silent {o['silent_failure']:5} ({100 * r['silent_failure_rate']:.2f}%, "
          f"{'exhaustive' if r['exhaustive'] else f'interval {100 * lo:.2f}-{100 * hi:.2f}%'})  "
          f"coverage {'n/a' if cov is None else f'{100 * cov:.2f}%'}  {r['verdict']}")


def campaign_args(p):
    p.add_argument("--faults", type=int, default=0, help="number of faults, 0 = exhaustive")
    p.add_argument("--cycles", type=int, default=256)
    p.add_argument("--seed", type=int, default=42)


def main(argv=None):
    ap = argparse.ArgumentParser(prog="fi_sim", description="Simulated fault injection on a PLIC model")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("run", help="run one campaign")
    p.add_argument("--protection", choices=PROTECTIONS, default="none")
    p.add_argument("--fault-model", choices=("sbu", "mbu2"), default="sbu")
    p.add_argument("--max-silent-rate", type=float, default=0.01)
    p.add_argument("--out", type=Path, default=Path("results/result.json"))
    campaign_args(p)
    p = sub.add_parser("matrix", help="run every protection with every fault model")
    p.add_argument("--out", type=Path, default=Path("results/summary.json"))
    campaign_args(p)
    p = sub.add_parser("cosim", help="compare the model with the Verilog RTL")
    campaign_args(p)
    p.set_defaults(faults=2000)
    p = sub.add_parser("sample-size", help="faults needed for an error margin")
    p.add_argument("population", type=int)
    p.add_argument("--margin", type=float, default=0.01)
    p.add_argument("--confidence", type=float, default=0.95)
    p = sub.add_parser("keygen", help="create an Ed25519 key pair")
    p.add_argument("prefix", type=Path)
    p = sub.add_parser("receipt", help="write the receipt of a result")
    p.add_argument("result", type=Path)
    p.add_argument("--key", type=Path, help="private key; without it the receipt is unsigned")
    p.add_argument("--out", type=Path, default=Path("results/receipt.json"))
    p = sub.add_parser("verify", help="repeat a campaign and check its result and receipt")
    p.add_argument("result", type=Path)
    p.add_argument("--receipt", type=Path)
    p.add_argument("--pub", type=Path, help="public key, for signed receipts")
    a = ap.parse_args(argv)

    if a.cmd == "run":
        r = Campaign(a.protection, a.fault_model, a.faults, a.cycles, a.seed,
                     max_silent_rate=a.max_silent_rate).run()
        save(a.out, r)
        show(r)
    elif a.cmd == "matrix":
        rs = [Campaign(prot, fm, a.faults, a.cycles, a.seed).run()
              for fm in ("sbu", "mbu2") for prot in PROTECTIONS]
        save(a.out, {"schema": "fpga-fi-summary/v3", "data_origin": "simulation", "results": rs})
        for r in rs:
            show(r)
    elif a.cmd == "cosim":
        failed = False
        for fm in ("sbu", "mbu2"):
            for prot in PROTECTIONS:
                n, bad = cosim(prot, fm, a.faults, a.cycles, a.seed)
                print(f"{prot:9}{fm:6}{n:7} faults, {len(bad)} disagreements", *bad[:3])
                failed |= bool(bad)
        return int(failed)
    elif a.cmd == "sample-size":
        print(sample_size(a.population, a.margin, a.confidence))
    elif a.cmd == "keygen":
        private, public = receipt.generate_key()
        a.prefix.parent.mkdir(parents=True, exist_ok=True)
        a.prefix.with_suffix(".key").write_bytes(private)
        a.prefix.with_suffix(".pub").write_bytes(public)
    elif a.cmd == "receipt":
        stmt = receipt.statement(load(a.result))
        save(a.out, receipt.sign(stmt, a.key.read_bytes()) if a.key else stmt)
        print("signed" if a.key else "unsigned", "receipt:", a.out)
    elif a.cmd == "verify":
        stmt = load(a.receipt) if a.receipt else None
        try:
            if stmt is not None and "payload" in stmt:
                if not a.pub:
                    raise ValueError("signed receipt: pass --pub")
                stmt = receipt.open_envelope(stmt, a.pub.read_bytes())
            elif a.pub:
                raise ValueError("the receipt is not signed")
            problems = receipt.check(load(a.result), stmt)
        except ValueError as e:
            problems = [str(e)]
        print("\n".join(problems) or "verified: re-execution gives the same result")
        return int(bool(problems))
    return 0


if __name__ == "__main__":
    sys.exit(main())
