# fpga-fi-docker

Dockerized environment for the FPGA fault injection simulator.

> **Status: simulation prototype. All published results are simulated data.**
> Detection rates are preset parameters of the simulator, not measurements on FPGA hardware. The figures must not be used as safety evidence, and no ISO 26262, DO-254 or IEC 61508 compliance is claimed.

`scripts/run_campaign.py` does not drive an FPGA: it draws random outcomes around a preset detection rate for each fault model (SEU 99.72%, bit-flip 98.94%, timing 97.31%) and reports fixed synthesis values. "PASS" in the reports therefore refers to a simulated campaign.

## Usage

```bash
make smoke-test    # simulated test with 100 faults
make quick-demo    # simulated campaign with 1,000 faults
make dashboard     # local dashboard on port 8080
```
