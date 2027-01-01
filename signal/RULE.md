# From the lamps to an effect on the street

Written on 1 January 2027, **before** the campaigns. A pilot with other seeds may show an ending that fits no line; then a line is added here, with its date, before the campaigns start.

## What is simulated

- The signal program runs on Ibex as logic gates. One second of the street is 200 clock cycles, not millions: the program has the same work to do, but it waits less.
- The program runs for 90 seconds, then **one bit of one register** changes, at a random cycle of the next 90 seconds. The lamps are recorded for 180 seconds, counted from the second of the fault.
- Two groups of faults, never added together: **working** (from the new second to the heartbeat that ends the work) and **waiting** (the rest). On a real chip almost all the time is waiting.
- Not hit: the memory, the lamp latch, the clock, the second counter, the detector, the monitor, the watchdog.

## Reading the lamps

The lamps keep the last value written. Bits: 1 avenue green, 2 side green, 4 walk, 8 flash. Flash wins over the others. No green means red.

| Bits | Letter |
|---|---|
| flash | F |
| avenue and side green, or avenue green and walk | X |
| avenue green | M |
| side green, with or without walk | S |
| none, or walk alone | R |

One letter for each second: the lamps at its end. A wrong value corrected within the same second is counted apart and not used, because on a real chip it would last microseconds.

## The rule, first line that fits

| | What the lamps did in the 180 seconds | Effect |
|---|---|---|
| 1 | X for two seconds or more | `conflict` |
| 2 | X for one second | `conflict_once` |
| 3 | the same as without the fault | `none` |
| 4 | last 90 seconds all F | `flash` |
| 5 | last 90 seconds all M | `stuck_main` |
| 6 | last 90 seconds all S | `stuck_side` |
| 7 | last 90 seconds all R | `stuck_red` |
| 8 | last 90 seconds as without the fault | `brief` |
| 9 | last 90 seconds as without the fault, 30 seconds late | `local_plan` |
| 10 | last 90 seconds as without the fault, late by another time | `late_clock` |
| 11 | in the last 90 seconds the green passes between avenue and side street with fewer than 5 seconds of red | `short_clearance` |
| 12 | no flash in the last 90 seconds: the plan runs with other wrong times | `wrong_plan` |
| 13 | anything else | `unclassified`: it stops the count |

Lines 11 and 12 were added on 1 January 2027 after the pilot (seed 777, 300 runs for each group, not used in the results) and before the campaigns. The compiler keeps the times of the plan in registers, so one wrong bit changes the plan for good.

`conflict_once`, `brief`, `stuck_red`, `short_clearance` and `wrong_plan` are new effects. In the city the first two last one second (both green; all red), the others as long as the old ones. One case stands for many: `short_clearance` is a side green that lasts until the avenue green, without red; `wrong_plan` is an avenue green 16 seconds shorter, with red in its place; `late_clock` is always 20 seconds.

Counted apart, whatever the effect: runs in which, at least once, the green passes from one street to the other with fewer than 5 seconds of red.

## Three arrangements, judged on the same runs

1. **Nothing**: the rule above.
2. **Monitor and watchdog**, separate circuits that are taken as sound. The monitor sees X: `conflict_caught`. The watchdog misses the heartbeat for 3 seconds: `flash`. The earlier one wins, and the lamps flash until somebody comes. If neither acts, the rule above.
3. **Two processors that check each other (lockstep), with monitor and watchdog**: any alert forces `flash` until somebody comes. If there is no alert, as in 2.

Faults in the second processor matter only for 3: a false alarm also makes the street flash. So 1 and 2 use faults in the main processor; 3 uses faults in both, each in proportion to its number of registers.

## A fourth arrangement: restart after the alert

Added on 1 January 2027, after the results of the first three and before any run with the restart. The faults are the same, one by one (same seeds), so that the arrangements can be compared.

4. **Lockstep with restart.** At an alert a separate circuit, taken as sound, forces red on both streets until five full seconds have passed (six letters), loads the program again from a read-only copy and resets both processors for four cycles. The program then reads the clock and goes on with the plan. At the fourth alert it gives up: `flash` until somebody comes. Monitor and watchdog stay.

With at least one alert and no flash from the circuit:

- lamps as without the fault: `none` (the restart fell where the lamps were red anyway);
- the only wrong letters are R, at most six for each restart: `restart`, a new effect. In the city it is six seconds of red;
- anything else: the monitor, the watchdog and the first rule, as in 2.

With no alert: as in 2.
