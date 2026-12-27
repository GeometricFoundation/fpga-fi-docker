"""Bit-accurate model of a small RISC-V PLIC-style interrupt controller.

Eight sources, one target. The state is held as one integer so that any
storage bit can be flipped. The same behaviour is described in Verilog in
rtl/plic_ft.v; `python -m fi_sim cosim` compares the two fault by fault.

State layout (51 bits):
  [23:0]  priority of sources 1..8, 3 bits each
  [31:24] enable      [34:32] threshold
  [42:35] pending     [50:43] in service (claimed, not completed)
"""

BASE_BITS = 51
MASK = (1 << BASE_BITS) - 1
WORDS = [(3 * i, 3) for i in range(8)] + [(24, 8), (32, 3), (35, 8), (43, 8)]
WIDTH = {"none": 51, "parity": 63, "tmr": 153, "lockstep": 102}
PROT_ID = {"none": 0, "parity": 1, "tmr": 2, "lockstep": 3}
PROTECTIONS = tuple(WIDTH)

# A stimulus is (req, claim, comp_v, comp_id, cfg_we, cfg_addr, cfg_data).


def comb(s, stim):
    """Return (next state, irq, claimed id) for one clock cycle."""
    req, claim, comp_v, comp_id, cfg_we, cfg_addr, cfg_data = stim
    en, thr = (s >> 24) & 0xFF, (s >> 32) & 7
    pend, ins = (s >> 35) & 0xFF, (s >> 43) & 0xFF
    best = best_prio = 0
    active = pend & en
    if active:
        for i in range(8):
            if active >> i & 1:
                prio = (s >> (3 * i)) & 7
                if prio > best_prio:  # ties go to the lowest identifier
                    best, best_prio = i + 1, prio
    irq = int(best_prio > thr)
    claim_oh = 1 << (best - 1) if claim and best else 0
    comp_oh = (1 << (comp_id - 1)) & en if comp_v and 1 <= comp_id <= 8 else 0
    pend_n = (pend & ~claim_oh) | (req & ~ins & ~claim_oh)
    ins_n = (ins | claim_oh) & ~comp_oh
    n = (s & ((1 << 35) - 1)) | (pend_n & 0xFF) << 35 | (ins_n & 0xFF) << 43
    if cfg_we:
        if 1 <= cfg_addr <= 8:
            sh = 3 * (cfg_addr - 1)
            n = n & ~(7 << sh) | (cfg_data & 7) << sh
        elif cfg_addr == 9:
            n = n & ~(0xFF << 24) | (cfg_data & 0xFF) << 24
        elif cfg_addr == 10:
            n = n & ~(7 << 32) | (cfg_data & 7) << 32
    return n, irq, best if claim else 0


def parity_bits(s):
    p = 0
    for i, (lo, size) in enumerate(WORDS):
        p |= (bin((s >> lo) & ((1 << size) - 1)).count("1") & 1) << i
    return p


def advance(prot, st, stim):
    """One cycle of the protected design: (next state, (irq, id), alarm)."""
    if prot == "none":
        n, irq, cid = comb(st, stim)
        return n, (irq, cid), False
    if prot == "parity":
        s = st & MASK
        n, irq, cid = comb(s, stim)
        return n | parity_bits(n) << BASE_BITS, (irq, cid), parity_bits(s) != st >> BASE_BITS
    if prot == "tmr":
        a, b, c = st & MASK, (st >> BASE_BITS) & MASK, st >> (2 * BASE_BITS)
        n, irq, cid = comb(a & b | a & c | b & c, stim)
        return n | n << BASE_BITS | n << (2 * BASE_BITS), (irq, cid), not a == b == c
    if prot == "lockstep":
        na, ia, ca = comb(st & MASK, stim)
        nb, ib, cb = comb(st >> BASE_BITS, stim)
        return na | nb << BASE_BITS, (ia, ca), (ia, ca) != (ib, cb)
    raise ValueError(f"unknown protection: {prot}")
