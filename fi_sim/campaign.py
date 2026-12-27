"""Deterministic fault injection campaigns on the PLIC model."""
import hashlib
import json
import random
from pathlib import Path

from . import __version__
from .model import PROTECTIONS, WIDTH, advance, comb
from .stats import wilson

CONFIG_CYCLES = 10  # registers are programmed here; faults start afterwards
OUTCOMES = ("masked", "latent", "detected_safe", "detected_failure", "silent_failure")


def canonical(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":")).encode()


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def source_digests():
    """SHA-256 of the files that determine the results (line endings normalised)."""
    root = Path(__file__).resolve().parent
    return {f"fi_sim/{n}": sha256((root / n).read_bytes().replace(b"\r\n", b"\n"))
            for n in ("campaign.py", "model.py", "stats.py")}


def make_workload(cycles, seed):
    """Interrupt traffic: requests, claims, completions, register refreshes.
    Open loop: claims and completions follow the fault-free run."""
    rnd = random.Random(seed).random
    regs = {i: 1 + int(rnd() * 7) for i in range(1, 9)}
    regs[9] = 0xFF ^ 1 << int(rnd() * 8)  # one source left disabled
    regs[10] = 2
    state, in_service, out = 0, [], []
    for c in range(cycles):
        if c < CONFIG_CYCLES:
            stim = (0, 0, 0, 0, 1, c + 1, regs[c + 1])
        else:
            req = sum(1 << i for i in range(8) if rnd() < 0.04)
            irq = comb(state, (0,) * 7)[1]
            claim = int(irq and rnd() < 0.5)
            done = in_service.pop(0) if in_service and rnd() < 0.3 else 0
            addr = 1 + int(rnd() * 10) if rnd() < 0.02 else 0
            stim = (req, claim, int(done > 0), done, int(addr > 0), addr, regs.get(addr, 0))
        state, _, cid = comb(state, stim)
        if cid:
            in_service.append(cid)
        out.append(stim)
    return out


class Campaign:
    def __init__(self, protection="none", fault_model="sbu", faults=0, cycles=256,
                 seed=42, confidence=0.95, max_silent_rate=0.01):
        if protection not in PROTECTIONS:
            raise ValueError(f"protection must be one of {PROTECTIONS}")
        if fault_model not in ("sbu", "mbu2"):
            raise ValueError("fault_model must be sbu or mbu2")
        if cycles <= CONFIG_CYCLES or faults < 0:
            raise ValueError("cycles must exceed 10 and faults must not be negative")
        self.config = dict(protection=protection, fault_model=fault_model, faults=faults,
                           cycles=cycles, seed=seed, confidence=confidence,
                           max_silent_rate=max_silent_rate)
        self.prot, self.cycles = protection, cycles
        self.stims = make_workload(cycles, seed)
        self.states, self.outputs = [0], []
        for stim in self.stims:
            n, out, alarm = advance(protection, self.states[-1], stim)
            if alarm:
                raise RuntimeError("alarm raised in the fault-free run")
            self.states.append(n)
            self.outputs.append(out)

    def fault_list(self):
        """Every (cycle, bit) pair, or a seeded sample without replacement."""
        span = 2 if self.config["fault_model"] == "mbu2" else 1
        places = WIDTH[self.prot] - span + 1
        space = places * (self.cycles - CONFIG_CYCLES)
        idx = list(range(space))
        n = self.config["faults"]
        if 0 < n < space:
            rnd = random.Random(self.config["seed"] + 1).random
            for i in range(n):
                j = i + int(rnd() * (space - i))
                idx[i], idx[j] = idx[j], idx[i]
            idx = idx[:n]
        return [(CONFIG_CYCLES + i // places, i % places, span) for i in idx], space

    def inject(self, cycle, bit, span=1):
        """Flip `span` adjacent bits at the clock edge ending `cycle`."""
        st = self.states[cycle + 1] ^ ((1 << span) - 1) << bit
        alarm = False
        for c in range(cycle + 1, self.cycles):
            n, out, al = advance(self.prot, st, self.stims[c])
            alarm = alarm or al
            if out != self.outputs[c]:
                return "detected_failure" if alarm else "silent_failure"
            st = n
            if st == self.states[c + 1]:
                return "detected_safe" if alarm else "masked"
        if alarm:
            return "detected_safe"
        return "latent" if st != self.states[self.cycles] else "masked"

    def run(self):
        faults, space = self.fault_list()
        counts = dict.fromkeys(OUTCOMES, 0)
        for f in faults:
            counts[self.inject(*f)] += 1
        n, conf = len(faults), self.config["confidence"]
        exhaustive = n == space
        silent = counts["silent_failure"]
        detected = counts["detected_safe"] + counts["detected_failure"]
        effective = n - counts["masked"]
        lo, hi = wilson(silent, n, conf, space)
        width = WIDTH[self.prot]
        return {
            "schema": "fpga-fi-result/v3",
            "data_origin": "simulation",
            "tool_version": __version__,
            "config": self.config,
            "workload_sha256": sha256(canonical(self.stims)),
            "sources_sha256": source_digests(),
            "fault_space": space,
            "injected": n,
            "exhaustive": exhaustive,
            "storage_bits": width,
            "outcomes": counts,
            "silent_failure_rate": round(silent / n, 8),
            "silent_failure_interval": [round(lo, 8), round(hi, 8)],
            "detection_coverage": round(detected / effective, 8) if effective else None,
            "sensitive_bits": round(silent / n * width, 4),
            "verdict": "PASSED" if hi <= self.config["max_silent_rate"] else "FAILED",
        }
