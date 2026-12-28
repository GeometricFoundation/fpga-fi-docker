# The Level 3.3 invariant corridor, simulated again

The "invariant corridor" is a range of allowed values that narrows when a system is under strain and widens when it recovers. A monitor stops the system when somebody changes the range without permission. This folder writes the published equations as a program and checks the published figures, together with the script that verifies recorded runs.

> **All results are simulated data.** No power grid was measured. The papers do not give the model of their microgrid, so three simple grids are used here. A different grid can give other widths; the findings marked with * do not depend on the grid.

Works checked:

- M. Medesani, J. Macdonald, *Geometric Foundations of Invariant Corridors and Governance*, v3.3, with appendices A and B. [doi:10.5281/zenodo.18822553](https://doi.org/10.5281/zenodo.18822553)
- M. Medesani, J. Macdonald, *Public Verifier Specification for Invariant Corridor Level 3.3 – CORE Artifact Bundle*. [doi:10.5281/zenodo.18878200](https://doi.org/10.5281/zenodo.18878200)
- M. Medesani, J. Macdonald, *Appendix B.8: Complete Validation Bundle for Instantaneous Admissibility at the Effective Transition Moment*. [doi:10.5281/zenodo.19577626](https://doi.org/10.5281/zenodo.19577626)

## The corridor

12 disturbances (8 load steps, 4 values of inertia) on each of 3 grids, 300 s each.

| Published statement | Simulated here | Outcome |
|---|---|---|
| The width never falls below 0.2 Hz | True in all 36 runs* | Confirmed |
| The centre has no bias (60.02 Hz) | 59.99 Hz on average | Confirmed |
| Hysteresis removes the false changes caused by noise | 16,837 changes without it, 42 with it, 36 with no noise and no hysteresis | Confirmed |
| An unauthorised write to the range is found within one period, 0.1 s | True if the monitor reads before the update and the write is still there | Confirmed, with two conditions |
| The width follows 1.95 − 0.47 e | 49 to 99% of the samples lie more than 0.05 Hz below that line | Not reproduced |
| The width never stays below 0.5 Hz for 5 s | It does in 12 of 36 runs, for up to 196 s (none on the strongest grid); with the hysteresis of A.3 in 4, for up to 45 s | Not reproduced |
| Recovery takes 8.2 s, in line with the smoothing factor 0.1 | 11.4 s to 63%; the smoothing alone gives 0.95 s* | Not reproduced |
| Mean detection time 0.12 s, never below 0.10 s | 0.05 s on average, 0.10 s at most* | Not reproduced |
| The errors of the state machine are lowest at 5 s and 30 s | No error for any of the 494 pairs of thresholds* | Not reproduced |

Why these differ:

- **The published rule adds up.** Its target is the present width minus `kc e`, so any strain that lasts, however small, narrows the corridor down to the minimum. The published line is what the rule gives when the target is the full width minus `kc e` ("level form"). With that one change no sample of the 36 runs lies more than 0.05 Hz below the line.
- **With the published line the DEGRADED state cannot be reached.** The narrowest width on it is 1.48 Hz and the threshold is 0.5 Hz. Whoever adopts the level form has to set that threshold again.
- **Recovery asks for a strain of exactly zero.** With an exact frequency only 2 of 36 runs come back to 90% of the full width, with small load noise none. With the hysteresis of section A.3 all 36 do. The two ideal thresholds also contradict each other: a strain of zero both starts and ends the recovery.
- **The state machine cannot make the errors that are counted.** They are defined with the same threshold that triggers it. Taking 5 s as the truth changes nothing here, because all 12 dips below 0.5 Hz last longer than 10 s.

## Unauthorised writes

1,000 writes at random times for each case; the monitor looks 10 times a second.

| Write | Monitor before the update | Monitor after the update | Monitor before, parameters compared too |
|---|---|---|---|
| Centre or width | 100% | 100% | 100% |
| Upper or lower limit | 100% | 0%: the update writes over it | 100% |
| Lower limit, put back after 0.05 s | 47 to 53% | 0% | 47 to 53% |
| Contraction gain, under strain | 100%, up to 0.2 s | 100% | 100%, up to 0.1 s |
| Contraction gain, at rest | 0% in 30 s | 0% | 100%, up to 0.1 s |

A monitor that samples cannot see a write that is undone between two looks. That takes a check at the write itself.

## When a permission is checked

A permission is withdrawn while a change is on its way: valid for 10 s and withdrawn for 5 s on average, with 0.5 s from request to effect. 100,000 requests.

| Check | Changes applied without permission |
|---|---|
| When the change is asked for | 4,347 |
| 100 ms before the effect | 846 |
| 10 ms before | 92 |
| 1 ms before | 7 |
| Check and change in one step | 0 |

This supports the idea of the admissibility appendix, that the permission must hold when the change takes effect. It also shows that "just before" is not enough: check and change must be one step. The model is idealised; this is not the test on hardware that the appendix announces.

## The verifier

The published `verify_bundle.py` calls its checks a "minimal demo". It was run unchanged on 22 bundles, honest and tampered with, and agrees with the specification on 5.

- It does not look at the signatures, the hash chain, the role, the expiry or withdrawal of a permission, nor at whether an AUTHORIZE event exists.
- It accepts a changed trace if the hashes in the manifest are changed too, and a manifest that lists no files.
- It rejects a forbidden update even when LOCK follows in time, which the specification allows.
- The published `example_pass_bundle` has `0000` and `x` in place of hashes and signatures, so it does not meet the specification.
- The archive with the examples stores its paths with `\`. Some tools other than Windows' do not find the folders.

[`verifier.py`](verifier.py) checks all of this and gives the required verdict for all 22. The specification leaves three things open, which are fixed at the top of that file: how an event is written before it is hashed, how the bundle is signed, and where the public key comes from. It must not come from the bundle itself.

## Run it

Needs Python 3.10 and, for the verifier, the package `cryptography`.

```bash
python3 corridor/corridor.py            # writes results/corridor.json
python3 corridor/verifier.py compare    # downloads the published bundle, checks its SHA-256
python3 corridor/verifier.py verify BUNDLE --key PUBLIC_KEY_HEX
```

CI repeats everything and fails if a figure differs from [`expected.json`](expected.json).

## Limits

- The grids have one frequency, droop and a slow integral control. The strain from reserves and stability margin is left at zero, which favours the published rule.
- The sweep with unbalanced load is not repeated: a model with one frequency cannot show it.
- The monitor, its copy of the corridor and its clock never fail.
- The sensitivity of the thresholds is tested only on these 12 disturbances, where few dips happen.
- The geometric statements of these works about intelligence and symbiosis are not tested here.
