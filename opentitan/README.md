# Fault injection on the OpenTitan interrupt controller

Simulated bit flips in the registers of a real design: [`rv_plic`](https://github.com/lowRISC/opentitan/tree/33741b2936d0e9f2f9b5394cabd9daf6dc861fe0/hw/top_earlgrey/ip_autogen/rv_plic), the interrupt controller of the OpenTitan Earl Grey chip, with 222 interrupt sources.

> **All results are simulated data.** No chip, FPGA or radiation source is used. This is an independent exercise, not reviewed or endorsed by lowRISC or the OpenTitan project. It is not a security or safety assessment.

## Results

Three random workloads (seeds 42 to 44), 200,000 sampled faults for each workload and firmware version. Each fault flips one bit of one flip-flop, once. The faults are drawn evenly from 1,854 flip-flops and 2,500 clock cycles.

| Silent failures | Seed 42 | Seed 43 | Seed 44 |
|---|---|---|---|
| Interrupt lost or bus hang, baseline firmware | 2.53% | 2.82% | 2.81% |
| Interrupt lost or bus hang, refresh firmware | 0.94% | 1.04% | 1.13% |
| Spurious interrupt, baseline firmware | 4.93% | 5.05% | 5.06% |
| Spurious interrupt, refresh firmware | 4.93% | 5.05% | 5.05% |

The 95% sampling intervals are at most 0.1 percentage points either side. They do not cover the choice of workload.

The refresh firmware is the same program, but when idle it keeps rewriting the enable and threshold registers, and the priorities of the sources in use, with their correct values. Where the lost interrupts and hangs come from, all seeds together:

| Registers | Flip-flops | Faults | Lost or hang, baseline | Lost or hang, refresh |
|---|---|---|---|---|
| Enable | 222 | 72,058 | 5,987 | 0 |
| Priority | 444 | 143,652 | 3,533 | 0 |
| Threshold | 2 | 611 | 591 | 0 |
| Interrupt gateway | 444 | 143,934 | 6,095 | 6,099 |
| Bus interface | 41 | 13,322 | 101 | 106 |
| All others | 701 | 226,423 | 0 | 0 |

What this shows, for these workloads:

- Rewriting the configuration registers removed every loss caused by them, about 62% of all losses. It needs no change to the hardware.
- The remaining losses come mostly from the gateway, whose state software cannot rewrite.
- Spurious interrupts do not change. They come mostly from the input synchroniser and the gateway. Firmware that checks the peripheral before acting can tolerate them.
- No failure came with an alarm. The built-in integrity checks protect bus transfers and register write enables, not the values stored in these registers. A full chip has further protections outside this block, which are not simulated.

About three quarters of the baseline faults were latent: the flipped bit stayed in the circuit without a visible effect, mostly in sources that this workload does not use. A workload with more sources enabled would give higher failure rates.

## Outcomes

| Outcome | Meaning |
|---|---|
| masked | no visible effect and nothing left in the circuit |
| latent | no visible effect, but the final state differs |
| reordered | every interrupt served, in a different order |
| lost | at least one request never served |
| spurious | the firmware is called with no request pending |
| hang | the bus stops answering |

An outcome is silent when there is no alert, bus integrity error or bus error response. Only lost, spurious and hang count as failures. A run with more than one gets the first that applies: hang, lost, spurious.

## Workload

Boot firmware gives 32 random sources a random priority from 1 to 3 and enables them. Peripherals then raise requests for 2,500 cycles, one every 20 to 79 cycles and sometimes three together, followed by 1,500 cycles to finish. The firmware claims, handles and completes each interrupt and reacts to what the controller really answers, so a fault changes what happens next.

## Run it

Linux x86-64 with Python 3.10 or later, Yosys, g++ and, for the cross-check, Verilator:

```bash
python3 opentitan/build.py                                          # fetch the sources and build
python3 opentitan/run.py check                                      # checks with known answers
python3 opentitan/run.py campaign --expect opentitan/expected.json  # about 4 minutes
python3 opentitan/build.py verilator
python3 opentitan/run.py crosscheck
```

The campaign writes `results/opentitan.json` with counts for each register group, the design commit, tool versions and digests of the test code.

## How it is checked

- **Pinned design.** 46 files are downloaded from one OpenTitan commit and their SHA-256 checked. They are not copied here or modified. The sv2v translator is pinned the same way.
- **Two simulators.** Campaigns use a gate-level netlist made with sv2v and Yosys. Verilator, built from the original SystemVerilog, repeats 4,000 faults. All outputs in all cycles must match; 411 of these faults change at least one output, and there were no differences.
- **Known answers.** Each of the 221 usable enable bits is flipped before traffic starts. The 27 sources with requests must lose them, the others must show nothing, and the refresh firmware must repair every one.
- **Repeatability.** CI repeats the campaigns and fails if any count differs from `expected.json`.

## Limits

- Only single bit flips in flip-flops. Combinational logic, clock, reset, multiple bits and FPGA configuration memory are not covered.
- The percentages apply to a fault that has already happened. They are not failure rates over time.
- The workloads are synthetic and the firmware is a model, not OpenTitan software.
- The refresh is rapid, one register at least every 8 idle cycles. A slower refresh would leave more time for a loss.
- The netlist uses generic gates and generic OpenTitan primitives, not the cells of the manufactured chip.

OpenTitan is copyright lowRISC contributors, under Apache 2.0.
