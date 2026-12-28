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

### Faults in the memory

A processor that restarts with the same memory meets the same wrong bit again. Here the system keeps a backup and goes back to the start of the current stage of the program. The steps build on each other:

1. **Backup.** A second memory is renewed at the start of each stage and checked while it is copied.
2. **Twin path.** The same processor computes each stage twice, with separate data and another algorithm. The paths never see each other; the system outside compares them.
3. **Paranoid.** Results leave only after the whole stage is agreed on and saved, the processor is reset between the paths, and two backups are kept.
4. **Two processors,** each with a memory of its own, and a spare memory.
5. **Torus.** The shape of the memory confines each path (see below).

9,000 faults per row, 3,000 for each program. "Right" counts the runs that ended with the right results and sent out no wrong value, with or without a restart. "Stopped" means that the system gave up but nothing wrong got out.

| One wrong bit in memory | Right | Stopped | Wrong |
|---|---|---|---|
| Same memory, no check bits | 5,823 | 0 | 3,177 |
| Same memory, check bits | 5,456 | 3,544 | 0 |
| Backup, no check bits | 5,850 | 0 | 3,150 |
| Backup, check bits | 9,000 | 0 | 0 |
| Twin path, no check bits | 8,978 | 13 | 9 |
| Twin path, check bits | 9,000 | 0 | 0 |

- **A backup needs a check.** Without check bits nobody notices the wrong bit, and the backup changes nothing.
- **Check bits without a backup only stop the system.** The restart finds the same wrong bit.
- **All later systems with check bits had 9,000 of 9,000 right,** also with two adjacent wrong bits and with the same bit wrong in memory and backup.

**How the restart works.** An alert drops the waiting stores and resets the processor. The memory is restored from the last backup, and the stage starts again from its first instruction. If two such restarts do not help, the paranoid systems go back to the backup before. From the fifth restart they load the program again, and after more than six they stop.

### A memory closed like a torus

This part applies *Geometric Containment in Nested Simulation Hierarchies* (M. Medesani, rev. 2.0, [doi:10.5281/zenodo.18261770](https://doi.org/10.5281/zenodo.18261770); current revision [doi:10.5281/zenodo.18375294](https://doi.org/10.5281/zenodo.18375294)). The theory asks for containment that is "structural rather than merely procedural". Here the shape of the memory confines a path, not a rule that software could break:

- **Space:** the addresses of a path run around a ring and return to its start. No address leads outside.
- **Time:** a turn counter outside the processor connects one ring at a time. In a turn, the memory, ports and inputs of the other path are not there.
- **Boundary:** the position in space and time is mixed into the check bits of every word. A word met in the wrong place does not fit.
- **Closed walk:** two walkers go around each ring without end, in opposite directions, and add up all stored bits. Every bit has a weight of its own. A round must close at the expected total, so one wrong bit anywhere keeps it open, even in a word that no program ever reads.

At the end of a stage, and of the program, the processor waits for a whole new round before any result leaves.

| 9,000 faults per kind | Torus, no check bits | Three sources, torus | Two processors and a spare, torus |
|---|---|---|---|
| One wrong bit | 8,805 + 195 | 8,815 + 185 | 8,935 + 65 |
| The same bit wrong in memory and backup | 8,796 + 204 | 8,782 + 218 | 8,940 + 60 |
| Two adjacent bits | 8,770 + 230 | 8,761 + 239 | 8,937 + 63 |
| One bit in each of two words | 8,858 + 142 | 8,871 + 129 | 8,958 + 42 |
| One wrong bit in the total of a walker | 9,000 + 0 | 9,000 + 0 | 9,000 + 0 |
| One walker always says "closed", and one wrong bit | 8,593 + 407 | 8,587 + 413 | 8,580 + 420 |

The first number counts runs in which the fault was found and recovered before the end. The second counts faults that came after the last round had passed: the results were already right, and the next round finds the bit. No run gave a wrong result and no wrong bit stayed hidden.

- **What the walk adds.** Without it, 20,869 of 27,000 wrong bits stayed unnoticed in the torus without check bits, and 129 runs went wrong.
- **What it costs.** A fault-free run takes 20,064 cycles instead of 7,776 (`crc`), 27,827 instead of 11,443 (`matrix`) and 19,366 instead of 11,174 (`sort`). A restart costs a median of 5,581 to 6,144 more.
- **It is not the only way to zero wrong results.** The paranoid systems without the torus had none either in these campaigns. They stopped in a few runs without check bits, and they do not notice a wrong bit that nobody reads.
- **What this shows and what not.** It is an engineering translation of a part of the theory. The results measure this simulated memory; they do not prove the theory. Mixing the address into check bits and walking through a memory to check it are known techniques in safety and security chips.

A wrong address wire for one access is a test of the boundary: the word read is intact, but it is the wrong word.

| One wrong address wire | Right | Wrong |
|---|---|---|
| Backup, check bits | 1,610 | 7,390 |
| Twin path, check bits | 9,000 | 0 |
| Paranoid, three sources | 9,000 | 0 |
| Three sources, torus | 9,000 | 0 |
| Two processors and a spare, torus | 9,000 | 0 |

### Faults in the arbiter

The arbiter is everything outside the processors that counts, compares, switches and decides: the turn, the stage, the watchdog, the values that wait for the other path, the switches between memories, the outputs. In the tables above it never fails. Here it does, in the system with two processors, a spare and the torus.

- **One arbiter:** its registers and decisions are used as they are.
- **Three arbiters:** every register exists three times, each copy with its own parity bits. A copy that does not fit its parity is left out and the others vote. If no copy fits, the system starts again from the program image. Three judges take each decision and all must agree to go on. A judge that is alone against the two others twice is excluded.

| Fault in the arbiter | Runs | One arbiter: wrong or hung | One arbiter: stopped | Three arbiters: wrong or stopped |
|---|---|---|---|---|
| One control bit flips | 9,000 | 135 | 2 | 0 |
| One bit of a value it holds flips | 9,000 | 406 | 0 | 0 |
| One control bit stuck for good | 3,000 | 477 | 803 | 0 |
| One judge always says yes, and one wrong bit in memory | 9,000 | 1,803 | 0 | 0 |
| One judge always says no | 3,000 | 0 | 3,000 | 0 |
| The same control bit in two copies | 9,000 | | | 0 |
| The same control bit in all three copies | 9,000 | | | 0 |
| Two judges always say yes, and one wrong bit in memory | 9,000 | | | 0 |

- **A single arbiter was the weak point.** A wrong bit in an output register reaches the outside at once, and one flipped bit can declare the program finished too early. "Hung" means that nothing wrong got out but the system never came to an end.
- **With three arbiters all 60,000 runs ended right.** Flips in one or two copies changed nothing. When all three were hit the system started again and recovered.
- **Part of this holds by construction.** A vote over three copies hides a fault in one of them; the runs check that the model has no path around the vote. The arbiter is a behavioural model, not gates: faults inside the voting logic itself are not simulated.
- **The last vote is outside.** Each output leaves three times, and whoever receives it must vote.

### Wrong inputs, faults for good, both cores

Inputs come from one, two or three sources outside the processor. A value reaches the two paths only when the sources agree. 1,500 faults per row.

| Wrong input | One source | Two sources | Three sources |
|---|---|---|---|
| One source wrong once | wrong | right | right |
| One source sends one wrong bit every time | wrong | stopped | right |
| One source sends a wrong value that looks valid | wrong | stopped | stopped |
| Two sources send the same wrong value | wrong | wrong | stopped |
| Same wire wrong, or same old record, in all | wrong | wrong | stopped |
| All send the same wrong value within the limits | wrong | wrong | wrong |

One wrong bit after the check, on the way to one path, was always caught: 1,500 of 1,500 runs ended right.

The last row has no cure inside the system: if every source says the same plausible thing, nothing is left to compare it with. The three sources send each value in different forms. An early version rotated it by 11 places, and one wrong wire could then make two sources agree on a wrong value; 12 places exclude that.

| 3,000 lasting faults | Right | Stopped | Wrong |
|---|---|---|---|
| Memory cell stuck, two processors | 1,481 | 1,519 | 0 |
| Memory cell stuck, two processors and a spare | 3,000 | 0 | 0 |
| Flip-flop stuck, one processor | 1,780 | 1,220 | 0 |
| Flip-flop stuck, one processor, torus | 1,804 | 1,196 | 0 |
| Flip-flop stuck, two processors | 3,000 | 0 | 0 |

**The same flip in both cores, one cycle apart,** stays the hardest case. Of 9,000 pairs 901 gave a wrong result with backup and check bits, 351 when a watchdog was added, and 0 with the twin path. Each system with the torus had 90,000 pairs, again with none wrong: at 95% confidence, fewer than 1 in 30,000. An earlier version let both paths go on together past the last stage and send wrong values that agreed; the system now refuses a stage that does not exist.


## Method
- **Design:** the unmodified Ibex sources in the OpenTitan repository, at the commit in `opentitan/sources.json`, with every file checked against a SHA-256 digest (`sources.json`).
- **Configuration:** RV32IMC, lockstep offset of one cycle, single-cycle multiplier, write-back stage, flip-flop register file. Instruction cache, memory protection, bit manipulation, debug triggers and performance counters are left out.
- **Simulator:** sv2v and Yosys turn the design into gates, which `compile.py` turns into C++ that runs 64 faults at once.
- **Faults:** one bit of one flip-flop flips once, in a random cycle. All 5,586 flip-flops and all cycles of the program are equally likely.
- **Reaction:** [`reaction.h`](reaction.h) models the system around the processor: waiting stores, reset, memory, backups, inputs, the torus and the arbiter. The processor itself is unchanged.
- **Programs:** CRC-32 of 64 bytes, a 6x6 matrix product, and a sort of 24 numbers, compiled from [`programs/main.c`](programs/main.c). The versions with checkpoints are in [`programs/resume.c`](programs/resume.c), those with a twin path in [`programs/paths.c`](programs/paths.c).

## How it is checked

- The programs' fault-free results equal those computed separately in Python.
- 1,500 faults (500 per program) are repeated in Verilator from the original SystemVerilog. Outputs and alerts must be identical in every cycle.
- Synthesis drops 196 flip-flops that no logic reads. Each is flipped once in Verilator and must change nothing.
- Every bit of the output comparison registers is flipped and must raise the alert in the next cycle.
- 1,800 more runs with two flips or with a restart are repeated in Verilator in the same way.
- Two flips that undo each other must leave no trace (300 pairs per program).
- 40 runs for each kind of memory, input and lasting fault, on each system and program, are repeated in Verilator in the same way.
- Without a fault in the arbiter, one and three arbiters must give identical runs (320 faults per program).
- Every one of the 39 stored bits of an instruction in use is flipped: each must raise the alert, and correction must hide each.
- CI repeats the campaigns and fails if a count differs from [`expected.json`](expected.json), [`expected-reaction.json`](expected-reaction.json) or [`expected-memory.json`](expected-memory.json).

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
python3 ibex/memory.py check
python3 ibex/memory.py memory      # writes results/ibex-memory.json
python3 ibex/memory.py crosscheck
python3 ibex/memory.py memory --program crc --part 1 6   # one program, every sixth campaign
```

## Limits

- Flip-flops, memory words, memory addresses and inputs receive faults: no faults in logic gates, clock or reset. Lasting faults are one stuck flip-flop or one stuck memory cell.
- Faults common to both cores are imitated by flipping the same bit in each. A disturbed clock or supply would do more than that. The register file is not in these pairs: its shadow copy is the error-detecting code, not a second set of registers.
- The clock gate is replaced by a clock that never stops.
- The integrity bits that Ibex sends with each store are not checked.
- The time lost by holding stores is not modelled; a load that needs a waiting store gets its value at once.
- The reset always works. The test of a spare memory and the logic that votes always work too. The other parts outside the processors get faults only in the section on the arbiter.
- The time to copy a memory of 2,048 words is counted only with the torus. The torus needs a memory with two ports. The two processors take turns; they do not run at the same time.
- Inputs are checked against a largest value, not against how they change over time.
- Three short programs without interrupts. Other software gives other rates.
- Zero failures without an alert means none in this sample, not that none exist.
