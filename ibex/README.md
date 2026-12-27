# Ibex with lockstep: simulated fault injection

[Ibex](https://github.com/lowRISC/ibex) is the open 32-bit RISC-V processor used in OpenTitan. With its `SecureIbex` option, a second "shadow" core repeats every instruction one cycle later and an alert is raised when the two disagree. This folder flips single bits in that processor while it runs three small programs.

> **All results are simulated data.** They are not a certification, not a safety case and not a measurement on a chip. The results describe the configuration below, not OpenTitan's Earl Grey chip.

## Results

60,000 random single bit flips per program, seed 42.

| Program | Main core flips that break the program | Of these, without an alert | 95% upper bound |
|---|---|---|---|
| `crc` | 4,344 of 25,292 (17.2%) | 0 | 0.09% |
| `matrix` | 5,146 of 25,310 (20.3%) | 0 | 0.08% |
| `sort` | 5,645 of 25,326 (22.3%) | 0 | 0.07% |

"Break" means a wrong result, an exception or a hang. In this campaign alerts are recorded but nothing reacts to them, so the second column shows what the same faults would do if nobody listened. The remaining 34,700 or so flips per program hit the lockstep block itself; none of them changed what the main core did.

Three things the table does not show:

- **The alert can come too late to stop a store.** In 357, 451 and 220 of the failures (`crc`, `matrix`, `sort`) the alert came one or two cycles after the first store that differed from the fault-free run. A system that must contain the error has to be able to hold or discard stores for two cycles.
- **Most alerts are harmless.** 80 to 84% of the runs with an alert still finished with the right results. Most of those faults hit the registers that delay and compare the signals of the two cores.
- **Many faults stay hidden.** 50 to 60% of the flips in the main core were still there when the program ended, with no effect and no alert. They could still matter later.

The register file, with 43% of the main core's flip-flops, accounts for 69% of the failures; the fetch stage for 23%.

### When the system reacts to the alert

Here an alert resets the processor, which then resumes from its last checkpoint in memory. Stores wait for 0, 1 or 2 cycles before they reach memory or the outside, and an alert discards those still waiting. 10,000 single flips per program; 2,485 of the 30,000 break the program when alerts are ignored.

| Reaction | Harmful faults recovered | Wrong value sent out, then recovered | Not recovered | Harmless faults made harmful |
|---|---|---|---|---|
| Restart, stores not held | 2,477 of 2,485 | 5 | 3 | 12 |
| Restart, stores held 1 cycle | 2,482 of 2,485 | 1 | 2 | 0 |
| Restart, stores held 2 cycles | 2,485 of 2,485 | 0 | 0 | 0 |

- **Two cycles are enough here,** as the delays above suggest. The 95% upper bound for harmful faults not recovered is 0.15%.
- **A restart can do damage if stores are not held.** In 12 runs the fault alone was harmless, but the program ended wrong after the restart. Holding stores for one cycle removed all 12.
- **Restarts are frequent.** 46 to 48% of all flips cause one, mostly for a harmless fault. A restart from a checkpoint costs a median of 324 to 809 cycles, against 1,828 to 2,713 when the program starts again from scratch.

### Two faults in one run

About 20,000 pairs of flips per program and kind, with alerts recorded only.

| Pair | Failures | Without an alert |
|---|---|---|
| Two random flips | 9,548 | 0 |
| A flip in the lockstep block, then a harmful one in the main core | 58,014 | 0 |
| Same bit in both cores, same cycle | 6,669 | 644 (9.7%) |
| Same bit in both cores, one cycle apart | 6,442 | 5,350 (83.0%) |

- **Independent faults are not the weak point in this sample.** Every flip-flop of the lockstep block was hit first, six times per program, and no failure went without an alert. In 35,124 of those pairs the first flip had already raised the alert on its own; the other 22,890 show that a silent flip in the block did not blind it to the second.
- **The same fault in both cores is.** The shadow core runs one cycle behind, so a flip that also arrives one cycle later can put both cores in the same wrong state. This pair is a deliberate worst case, not an estimate of how often it happens.
- **When both cores are hit in the same cycle, the delay helps, but not always.** `sort` misses 22% of these failures, `crc` and `matrix` 2 to 3%. Most misses start in the instruction fetch buffer. A likely reason is that `sort` waits for divisions: while a core waits its registers do not change, so the delay no longer separates the two.

## Method
- **Design:** the unmodified Ibex sources in the OpenTitan repository, at the commit in `opentitan/sources.json`, with every file checked against a SHA-256 digest (`sources.json`).
- **Configuration:** RV32IMC, lockstep offset of one cycle, single-cycle multiplier, write-back stage, flip-flop register file. Instruction cache, memory protection, bit manipulation, debug triggers and performance counters are left out.
- **Simulator:** sv2v and Yosys turn the design into gates, which `compile.py` turns into C++ that runs 64 faults at once.
- **Faults:** one bit of one flip-flop flips once, in a random cycle. All 5,586 flip-flops and all cycles of the program are equally likely.
- **Reaction:** [`reaction.h`](reaction.h) models the system around the processor: waiting stores, reset and memory. The processor itself is unchanged.
- **Programs:** CRC-32 of 64 bytes, a 6x6 matrix product, and a sort of 24 numbers, compiled from [`programs/main.c`](programs/main.c). The versions with checkpoints are in [`programs/resume.c`](programs/resume.c).

## How it is checked

- The programs' fault-free results equal those computed separately in Python.
- 1,500 faults (500 per program) are repeated in Verilator from the original SystemVerilog. Outputs and alerts must be identical in every cycle.
- Synthesis drops 196 flip-flops that no logic reads. Each is flipped once in Verilator and must change nothing.
- Every bit of the output comparison registers is flipped and must raise the alert in the next cycle.
- 1,800 more runs with two flips or with a restart are repeated in Verilator in the same way.
- Two flips that undo each other must leave no trace (300 pairs per program).
- CI repeats the campaigns and fails if a count differs from [`expected.json`](expected.json) or [`expected-reaction.json`](expected-reaction.json).

## Run it

Needs Python 3.10, Yosys, Verilator, g++ and `gcc-riscv64-unknown-elf`; sv2v and the sources are downloaded.

```bash
python3 ibex/compile.py            # programs and gate-level simulator
python3 ibex/run.py check
python3 ibex/run.py campaign       # writes results/ibex.json
python3 ibex/compile.py verilator
python3 ibex/run.py crosscheck
python3 ibex/reaction.py check
python3 ibex/reaction.py double    # writes results/ibex-double.json
python3 ibex/reaction.py recover   # writes results/ibex-recover.json
python3 ibex/reaction.py crosscheck
```

## Limits

- Only flip-flops receive faults: no faults in logic gates, clock, reset or memory, and no permanent faults.
- Faults common to both cores are imitated by flipping the same bit in each. A disturbed clock or supply would do more than that. The register file is not in these pairs: its shadow copy is the error-detecting code, not a second set of registers.
- The clock gate is replaced by a clock that never stops.
- The memory returns correct integrity bits, and the integrity bits that Ibex sends with each store are not checked.
- The time lost by holding stores is not modelled; a load that needs a waiting store gets its value at once.
- The memory and the checkpoints in it never fail, and the reset always works.
- Three short programs without interrupts. Other software gives other rates.
- Zero failures without an alert means none in this sample, not that none exist.
