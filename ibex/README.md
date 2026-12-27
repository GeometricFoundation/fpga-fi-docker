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

"Break" means a wrong result, an exception or a hang. Alerts are recorded but nothing reacts to them, so the second column shows what the same faults would do if nobody listened. The remaining 34,700 or so flips per program hit the lockstep block itself; none of them changed what the main core did.

Three things the table does not show:

- **The alert can come too late to stop a store.** In 357, 451 and 220 of the failures (`crc`, `matrix`, `sort`) the alert came one or two cycles after the first store that differed from the fault-free run. A system that must contain the error has to be able to hold or discard stores for two cycles.
- **Most alerts are harmless.** 80 to 84% of the runs with an alert still finished with the right results. Most of those faults hit the registers that delay and compare the signals of the two cores.
- **Many faults stay hidden.** 50 to 60% of the flips in the main core were still there when the program ended, with no effect and no alert. They could still matter later, or together with a second fault.

The register file, with 43% of the main core's flip-flops, accounts for 69% of the failures; the fetch stage for 23%.

## Method

- **Design:** the unmodified Ibex sources in the OpenTitan repository, at the commit in `opentitan/sources.json`, with every file checked against a SHA-256 digest (`sources.json`).
- **Configuration:** RV32IMC, lockstep offset of one cycle, single-cycle multiplier, write-back stage, flip-flop register file. Instruction cache, memory protection, bit manipulation, debug triggers and performance counters are left out.
- **Simulator:** sv2v and Yosys turn the design into gates, which `compile.py` turns into C++ that runs 64 faults at once.
- **Faults:** one bit of one flip-flop flips once, in a random cycle. All 5,586 flip-flops and all cycles of the program are equally likely.
- **Programs:** CRC-32 of 64 bytes, a 6x6 matrix product, and a sort of 24 numbers, compiled from [`programs/main.c`](programs/main.c).

## How it is checked

- The programs' fault-free results equal those computed separately in Python.
- 1,500 faults (500 per program) are repeated in Verilator from the original SystemVerilog. Outputs and alerts must be identical in every cycle.
- Synthesis drops 196 flip-flops that no logic reads. Each is flipped once in Verilator and must change nothing.
- Every bit of the output comparison registers is flipped and must raise the alert in the next cycle.
- CI repeats the campaigns and fails if a count differs from [`expected.json`](expected.json).

## Run it

Needs Python 3.10, Yosys, Verilator, g++ and `gcc-riscv64-unknown-elf`; sv2v and the sources are downloaded.

```bash
python3 ibex/compile.py            # programs and gate-level simulator
python3 ibex/run.py check
python3 ibex/run.py campaign       # writes results/ibex.json
python3 ibex/compile.py verilator
python3 ibex/run.py crosscheck
```

## Limits

- Only flip-flops receive faults: no faults in logic gates, clock, reset or memory, and no permanent or multiple faults.
- Faults that strike both cores at once, such as a disturbed clock or supply, are not modelled. Lockstep is weakest against these.
- The clock gate is replaced by a clock that never stops.
- The memory returns correct integrity bits, and the integrity bits that Ibex sends with each store are not checked.
- Nothing reacts to an alert, so recovery is not measured.
- Three short programs without interrupts. Other software gives other rates.
- Zero failures without an alert means none in this sample, not that none exist.
