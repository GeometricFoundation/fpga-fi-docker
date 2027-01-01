# A torus that guards the restore point

**Simulated data only.** Nothing here was measured on a chip or under a beam, and no compliance with a standard is claimed.

Two copies of the same work run on two plain [Ibex](https://github.com/lowRISC/ibex) RISC-V processors, along different paths. An arbiter compares them, stage by stage. Between stages, a memory shaped like a torus holds the last good state. If anything disagrees, the system goes back to that state, tries again and, if needed, swaps in a spare unit.

Earlier versions in this repository took the memory, its addresses and the channel to the arbiter as sound. Here they are logic gates too, and any of them can break: **the parts that check are tested like the parts that work.**

## Results

**341,184 simulated runs with faults, 31 kinds of fault, three programs: 0 wrong results, 0 stopped, 0 that never end.** The design was frozen before these runs, and their random seeds had not been used before.

"0 wrong" is a count, not a guarantee. With 0 failures in 7,680 runs of one kind of fault, the 95% upper limit is about 0.04%.

| kind | crc runs / right | matrix runs / right | sort runs / right | stopped | never ends | wrong | extra cycles after recovery (crc, matrix, sort) |
|---|---|---|---|---|---|---|---|
| address | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2036, 2141, 7106 |
| arbiter-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 717, 756, 3687 |
| arbiter-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2243, 2884, 7840 |
| arbiter-stuck-test | 1024 / 1024 | 1024 / 1024 | 1024 / 1024 | 0 | 0 | 0 | 1356, 3782, 1464 |
| bank | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1868, 1854, 6814 |
| bank-and-ibex | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 742, 660, 1556 |
| both | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2252, 1874, 5864 |
| both-test | 1024 / 1024 | 1024 / 1024 | 1024 / 1024 | 0 | 0 | 0 | 2186, 1125, 6830 |
| cell-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1855, 1771, 7449 |
| cell-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2930, 3084, 8261 |
| channel-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 926, 973, 4927 |
| channel-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1925, 3201, 4828 |
| column | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1831, 1810, 6622 |
| counter-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 806, 856, 3350 |
| counter-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 605, 755, 1693 |
| deposit-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 0, 0, 0 |
| deposit-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 0, 0, 0 |
| guardian-and-ibex | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 3069, 3531, 4800 |
| guardian-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1491, 1342, 4403 |
| guardian-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 4267, 4752, 6837 |
| ibex-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2145, 1388, 6210 |
| ibex-pair | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2072, 1453, 5427 |
| ibex-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 9495, 9271, 17292 |
| lost-writes | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1946, 2243, 5387 |
| output-once | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 0, 0, 0 |
| output-stuck | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 0, 0, 0 |
| row | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2930, 3083, 8218 |
| scattered | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2015, 1994, 7279 |
| square | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 1848, 1762, 7414 |
| two-banks | 2560 / 2560 | 2560 / 2560 | 2560 / 2560 | 0 | 0 | 0 | 2731, 2796, 7078 |

`once` is a flip that passes, `stuck` stays until the end. `ibex-pair` flips the same bit of both processors in the same cycle; `ibex-pair-inside` does so only in the registers inside the core, which both paths must share. The last kinds combine a part already broken with a second fault.

**Correction (1 January 2027), fault engine.** In the one-cycle fault campaigns, a flip on an input wire of a circuit could be applied twice and so cancel itself. About 40% of the channel runs, 18% of the deposit runs and 1% of the counter runs had no real fault. The engine is repaired and these campaigns, with the guardian one, were run again with a new seed: 30,720 runs, 0 wrong, 0 stopped. Stuck faults and the other kinds are not affected.

### An error found, and what it changed

An earlier version passed 221,184 runs without an error. A check with a new random seed then gave **1 wrong result in 53,760**, for the same bit flipped in both processors at once; 60,000 more pairs of that kind gave another one. Three weak points came out:

1. Both paths could be at work on the same value in the same cycle, so one flip gave both the same error. The second path now goes round the values half a turn ahead of the first (in the slow stage of `sort`, just behind it).
2. Values could go missing in both paths, and two silences agree. The counter now rejects addresses that do not exist and counts the values of each stage.
3. The first correction was not enough: 10 wrong in 80,000. The compiler had put the running value of both programs in the same register. The two programs now share no register except the stack pointer and the return address ([`programs.py`](programs.py) checks this).

The design was then frozen, and every campaign on this page was run again with seeds not used before.

The hardest case on its own, 120,000 pairs, half of them only in the registers inside the core: 0 wrong, 0 stopped.

### What the torus adds

The same faults in the memory, once with both sets of rings and once with the diagonals switched off, so that only the rows close. Extra cycles are for crc / matrix / sort.

| kind | right, rows and diagonals | right, rows only | mean extra cycles, rows and diagonals | mean extra cycles, rows only |
|---|---|---|---|---|
| row | 7,680 of 7,680 | 7,648 of 7,680 | 2,930 / 3,083 / 8,218 | 3,222 / 3,359 / 8,579 |
| two-banks | 7,680 of 7,680 | 7,680 of 7,680 | 2,731 / 2,796 / 7,078 | 9,966 / 10,026 / 14,039 |
| scattered | 7,680 of 7,680 | 7,680 of 7,680 | 2,015 / 1,994 / 7,279 | 3,512 / 3,480 / 8,824 |
| bank | 7,680 of 7,680 | 7,680 of 7,680 | 1,868 / 1,854 / 6,814 | 2,136 / 2,085 / 7,133 |
| address | 7,680 of 7,680 | 7,680 of 7,680 | 2,036 / 2,141 / 7,106 | 2,297 / 2,362 / 7,471 |
| square | 7,680 of 7,680 | 7,680 of 7,680 | 1,848 / 1,762 / 7,414 | 2,086 / 1,991 / 7,670 |
| column | 7,680 of 7,680 | 7,680 of 7,680 | 1,831 / 1,810 / 6,622 | 2,101 / 2,062 / 6,979 |
| cell-once | 7,680 of 7,680 | 7,680 of 7,680 | 1,855 / 1,771 / 7,449 | 2,101 / 2,001 / 7,794 |
| cell-stuck | 7,680 of 7,680 | 7,680 of 7,680 | 2,930 / 3,084 / 8,261 | 3,238 / 3,363 / 8,564 |
| lost-writes | 7,680 of 7,680 | 7,680 of 7,680 | 1,946 / 2,243 / 5,387 | 2,138 / 2,381 / 5,766 |
| bank-and-ibex | 7,680 of 7,680 | 7,680 of 7,680 | 742 / 660 / 1,556 | 843 / 753 / 1,744 |

Without the diagonals 0 of 84,480 runs gave a wrong result and 32 stopped, all of them with a broken row. With the diagonals 0 were wrong and 0 stopped. After the loss of two whole banks the diagonals also save time: the state is computed again, where the rows alone need a much longer recovery. So the torus helps the work to **finish**; correct results also come from the comparison of the two paths.

## How it works

- **Three units, two at work and one spare.** A unit is a plain Ibex, a guardian (`custode`) and a counter (`sportello`). There is no lockstep core: the comparison of the two paths does that job.
- **Memory.** Each path has 15 banks of 257 words: 8 for data, 1 spare, 4 for the rings, 2 for the log. One set of rings closes every row; the other closes every diagonal, which wraps around the edges as on a torus. The number of rows, 257, is prime. Two whole banks can be lost and computed again.
- **Restore point.** During a stage the rings do not change, so they describe the state at its start. Changes go to a log. At the end of the stage a walk writes a second pair of rings and compares a sum over all words; only then does the new state count.
- **Recovery.** Try again from the restore point; then use the spare unit for the first path, then for the second; then start again from the program image.
- **Arbiter.** Three copies, each with its own voter, a periodic self-test and spares.

## What is proved, and what is only tested

With Z3, for one fault at a time in the **arbiter**, with any value on any wire of one copy (2,228,100 wires and situations over the three programs): a sound copy stays sound, a broken copy does not spread, and a copy with any content becomes sound again in one cycle. No exceptions, no question left open.

The proof does not cover Ibex, the guardians, the counters, the channel or the memories. Those are covered by fault injection only. That the self-test finds a broken copy is measured, not proved: it finds every stuck fault in the arbiter for `crc` and `matrix`; for `sort` it misses 18, in gates that look redundant.

**Second simulator.** 624 runs with faults were repeated with Ibex from its original SystemVerilog in Verilator: 624 of 624 are the same. In the same runs 53.7 million steps of the circuits in `toro.v` were compared with their own source, in circuits without a fault: 0 differences.

## Cost

| | crc | matrix | sort |
|---|---|---|---|
| cycles, one plain Ibex | 4,894 | 2,893 | 2,806 |
| cycles, this system without faults | 7,305 (1.49x) | 8,905 (3.08x) | 10,246 (3.65x) |
| logic, in plain Ibex cores, with the spare circuits of the arbiter | 8.4 | 8.8 | 8.6 |

The memories add about 319,000 bits. At 0.55 gate equivalents per bit, our own estimate, that is about 2.9 more Ibex cores. The whole is then about 7.2 times a plain Ibex with 8 KiB of unprotected memory. **This is expensive**: more than published triplicated designs. Clock frequency was not measured.

**Correction (1 January 2027).** The cost of about 5.5 times published here was too low. It left out the two spare circuits kept for each part of the arbiter. With them, our estimate is about 7.2 times the area of a plain Ibex with its memory. The memory that holds the self-test patterns is still not counted, and it is large. The fault results do not change.

Where a wrong result costs more than silicon, we think the result aimed at already justifies this price. The next step is to bring it down: more simulations, aimed at the cost, will follow soon.

## Close to this work

[Who Checks the Checker?](https://arxiv.org/abs/2603.26637) (Rogenmoser et al., 2026) also puts faults in the checkers, on a complete RISC-V microcontroller. It costs far less area (2.71 times its baseline, against 3.48 for full triplication) and adds no cycles without faults. It injects transient faults. We looked at permanent faults, whole lost banks, replacement of broken parts, and a proof for the arbiter. The two sets of numbers are not directly comparable.

Triplication with voters, voters that test themselves, spares and parity along wrapped diagonals (as in EVENODD for disks) were all known. We have not found them combined in this way, but our search was not exhaustive.

## The theory

The design translates into circuits one part of *Geometric Containment in Nested Simulation Hierarchies* (M. Medesani, [doi:10.5281/zenodo.18375294](https://doi.org/10.5281/zenodo.18375294)): containment by the shape of the space, not by a rule. These results do not prove the theory. With 8 banks, closing the diagonals saves only about 2% of the words compared with open ones; what matters is having rings in two directions.

## Limits

- Faults in Ibex hit its flip-flops, not its combinational gates. The spare Ibex was not hit while idle.
- Taken as sound: the switch between units and memories beyond a single wire, clock and power of the circuits in `toro.v`, the program image, the inputs and the final receiver.
- Three small programs. Two independent faults were tried only in the combinations listed.
- Two paths that work at the same time can both be hit by one wide disturbance. Only the same bit in both was tried, and that kind did give wrong results before the design was corrected.

## Run it

```
python3 ibex/compile.py          # programs and netlist of Ibex
python3 ibex/toroid/run.py       # build, compare with the rules, short campaign
python3 ibex/toroid/run.py 2560  # the full campaign
```

`toro.v` holds the circuits, `nets/` their gates (made by `porte.py` and `reti.py` with Yosys), `arbitro-toro.cpp` the arbiter, `board.h` the system, `prova-toro.cpp` the proof, `patterns/` the self-test, `programs/` the two paths. Names and some comments in the sources are in Italian. The simulator and these texts were written with the help of Claude, an AI model by Anthropic.
