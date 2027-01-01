# A traffic light on Ibex: simulated faults

A small program in C drives the lamps of one intersection. It runs on [Ibex](https://github.com/lowRISC/ibex), simulated as logic gates with the same netlist as [`ibex/`](../ibex/README.md). One bit of one register changes, and the lamps are watched for three minutes. The [Smart City Lab](https://github.com/GeometricFoundation/smart-city-lab) then shows what each ending does to an invented street.

> **All results are simulated data.** Nothing was measured on a chip or on a real traffic controller. This is not a safety case.

## Results

24,000 faults: seeds 2027 and 2028, 3,000 for each part of the processor pair and each moment of the program. The same faults are used for every arrangement.

| Endings, faults in the main processor | Program waiting (6,000) | Program working (6,000) |
|---|---|---|
| Lamps right | 84.5% | 80.7% |
| Flashing | 8.4% | 9.9% |
| Other wrong lamps | 7.1% | 9.4% |
| Other wrong lamps, with a monitor of both greens and a watchdog | 6.8% | 9.1% |
| Other wrong lamps, with two processors that check each other (lockstep) | 0 | 0 |

- **A program that is alive can be wrong.** The watchdog helps little, because most wrong programs still send their heartbeat. They stay on one colour, run wrong times, or pass from one green to the other with too little red.
- **Both greens together were rare:** 1 run of 12,000.
- **Lockstep never missed wrong lamps here, but it also stops for harmless faults.** With the program waiting, 47.6% of all faults raise an alert, counting both processors in proportion to their registers. Of the alerts from the main processor, 54% came from faults that would have made the lamps wrong; those from the second processor never did.
- **A restart is enough for faults that pass.** When an alert forces red for six seconds, loads the program again and resets both processors, all 11,241 alerts ended with one restart and no other wrong lamp.

`0` is a count, not a promise.

## Limits

- One second of the street is 200 clock cycles. The program does the same work as on a real chip but waits much less.
- Only registers are hit, once in each run. Memory, inputs, lamp outputs, clock, monitor, watchdog and restart circuit are taken as sound.
- Permanent faults are not simulated here. The circuit gives up at the fourth alert, but no run reached it.
- The runs give the ending of a fault, not how often faults come. The processor pair has 2.36 times the register bits of the main processor, so it is also hit more often.
- The program was written for this test. It has no check of the time between two greens, which real controllers have.

## Run it again

```bash
python3 ibex/compile.py                     # the netlist of Ibex
python3 signal/run.py campaign run 2027     # or restart, or 2028
python3 signal/run.py crosscheck            # 240 runs again in Verilator, from the original sources
```

It needs Python 3, Yosys, g++ and, for the last line, Verilator. A campaign stops with an error if its raw results differ by one byte from those published. Each one took about two minutes on 24 threads.

## Files

| File | What it is |
|---|---|
| [`RULE.md`](RULE.md) | how the lamps become one ending, written before the campaigns |
| `signal.c`, `start.S` | the program |
| `signal.bin` | the program as it was compiled for these results, with GCC 16.1.0 and `-Os`; another compiler gives other bytes and other counts |
| `signal.cpp`, `sim-lanes.h` | the simulator |
| `judge.py`, `run.py`, `expected.json` | the rule as code, the commands, the digests of the raw results |
| [`results/`](results) | the raw results and their counts |

A first round of campaigns chose the registers in an order that depended on the version of the tools. It was made repeatable and run again on the same day, with the rule unchanged. Both rounds give the same picture; only the second is published.

To compile the program: `riscv64-unknown-elf-gcc -march=rv32imc_zicsr -mabi=ilp32 -Os -ffreestanding -nostdlib -static -Wl,--build-id=none -T ibex/programs/link.ld signal/start.S signal/signal.c -lgcc -o signal.elf`, then `riscv64-unknown-elf-objcopy -O binary signal.elf signal.bin`.
