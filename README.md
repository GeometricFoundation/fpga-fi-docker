# fpga-fi-docker

Simulated fault injection on a RISC-V PLIC-style interrupt controller.

> **All results are simulated data.** No FPGA is used. The figures are not safety evidence, and no ISO 26262, DO-254 or IEC 61508 compliance is claimed.

Every outcome is computed: the simulator flips bits in a bit-accurate model and compares it with a fault-free run. Versions before 3.0 drew results around preset detection rates; those figures should no longer be used.

## Quick start

Python 3.10 or later. Only signing needs a package.

```bash
python3 -m fi_sim matrix                       # all campaigns, exhaustive
python3 -m fi_sim run --protection parity      # one campaign
python3 -m fi_sim receipt results/result.json  # write its receipt
python3 -m fi_sim verify results/result.json --receipt results/receipt.json
python3 -m fi_sim sample-size 1000000 --margin 0.01
```

Other targets: `make test`, `make cosim` (needs Icarus Verilog), `make synth` (needs Yosys). `make docker` runs tests, co-simulation and campaigns in a container.

To sign receipts, create a key with `python3 -m fi_sim keygen ~/fi-key`, pass `--key` to `receipt` and `--pub` to `verify`. Keep the private key out of the repository.

## Results

Exhaustive campaigns, seed 42, 256 cycles. Cell counts come from Yosys synthesis for iCE40, without place and route, and include the fault injection port.

| Protection | Flip-flops | LUT4 | Silent failures, 1 bit | Silent failures, 2 adjacent bits |
|---|---|---|---|---|
| None | 51 | 182 | 48.70% | 57.18% |
| Parity per register | 63 | 261 | 0% | 32.49% |
| TMR registers, single voter | 153 | 449 | 0% | 0% |
| Lockstep, output comparison | 102 | 318 | 0% | 0% |

Zero means that none of the faults in this campaign caused a silent failure, not that none can.

## On a real design: OpenTitan

[`opentitan/`](opentitan/README.md) applies the same method to the interrupt controller of the OpenTitan Earl Grey chip, with firmware that reacts to each fault. With baseline firmware 2.5 to 2.8% of simulated bit flips silently lost an interrupt or hung the bus; firmware that keeps rewriting the configuration registers cut this to 0.9 to 1.1%.

## On a real processor: Ibex with lockstep

[`ibex/`](ibex/README.md) injects faults into the Ibex RISC-V processor and its lockstep shadow core. 17 to 22% of simulated bit flips in the main core broke the running program, and every one of those 15,135 failures raised an alert. In 4 to 9% of them the alert came one or two cycles after the first store that differed from the fault-free run. When stores were held for two cycles and an alert restarted the processor from a checkpoint, all 2,485 harmful faults of a second campaign were recovered. Lockstep missed 83% of the failures when the same bit flipped in both cores one cycle apart, the worst case tested.

A further series puts the faults in the memory, its addresses and the inputs, and restarts the processor from a backup. With check bits and a backup, all 9,000 single wrong bits were recovered or harmless. One wrong address wire still gave a wrong result in 7,390 of 9,000 runs; a twin path computed on the same processor cut this to 0. A memory closed like a torus, after [*Geometric Containment in Nested Simulation Hierarchies*](https://doi.org/10.5281/zenodo.18261770), also finds wrong bits that no program reads: 504,000 simulated faults in three such systems gave no wrong result. The price is 1.7 to 2.6 times the cycles. Faults in the arbiter that compares and decides did break a single arbiter; with three that vote, all 60,000 runs ended right.

## On a program that never ends: a traffic light

[`signal/`](signal/README.md) runs the controller of one intersection on the same Ibex and turns each fault into what the lamps do. With one processor, 7 to 9% of simulated register faults left the lamps wrong without flashing, and a watchdog hardly helped. With two processors that check each other none did, and a restart after the alert took six seconds of red. The [Smart City Lab](https://github.com/GeometricFoundation/smart-city-lab) shows the effect on an invented street.

## Archive

The [`results` branch](https://github.com/GeometricFoundation/fpga-fi-docker/tree/results) keeps the full result files of every checked run on `main`, with commit, run and SHA-256 digests.

## A different subject: the invariant corridor

[`corridor/`](corridor/README.md) simulates again the Level 3.3 invariant corridor of [Medesani and Macdonald](https://doi.org/10.5281/zenodo.18822553), a range of allowed values that narrows under strain. Of nine published statements tested, four are confirmed, one of them under two conditions, and five are not reproduced; the page gives the likely reasons. It also has a verifier for the recorded runs that checks what the [specification](https://doi.org/10.5281/zenodo.18878200) asks for.

## How it is checked

- `fi_sim/model.py` and `rtl/plic_ft.v` describe the same controller. CI runs 2,000 sampled faults for each of the 8 campaigns on both and requires identical outcomes.
- Tests cover priority, threshold and claim/complete rules, statistics, determinism, tampered results and signatures.

## Limits

These apply to the controller in `rtl/`; the other pages list their own.

- Only register faults are modelled. Configuration memory, combinational logic, clocks, the voter and the alarm logic are assumed fault-free.
- The controller was written for this project and has a simplified register interface: it is not a compliant PLIC.
- One synthetic workload. Claims and completions follow the fault-free run and do not react to a fault.
- Parity only raises an alarm; it corrects nothing.

Outcome definitions and receipt format: [specification](https://github.com/GeometricFoundation/fpga-fi-dashboard/blob/main/Specification.md). Results page: [dashboard](https://geometricfoundation.github.io/fpga-fi-dashboard/).
