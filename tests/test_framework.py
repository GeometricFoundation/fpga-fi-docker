"""Run with: python -m unittest -v"""
import copy
import shutil
import unittest

from fi_sim import receipt
from fi_sim.campaign import Campaign
from fi_sim.cosim import cosim
from fi_sim.model import comb
from fi_sim.stats import sample_size, wilson

IDLE = (0,) * 7


def state(prio, enable=0xFF, thr=0, pending=0, in_service=0):
    s = sum(p << 3 * i for i, p in enumerate(prio))
    return s | enable << 24 | thr << 32 | pending << 35 | in_service << 43


class Model(unittest.TestCase):
    def test_highest_priority_wins_and_ties_go_to_lowest_id(self):
        s = state([1, 5, 5, 2, 0, 0, 0, 0], pending=0b1111)
        n, irq, cid = comb(s, (0, 1, 0, 0, 0, 0, 0))
        self.assertEqual((irq, cid), (1, 2))
        self.assertEqual((n >> 35) & 0xFF, 0b1101)
        self.assertEqual(n >> 43, 0b0010)

    def test_threshold_masks_notification_but_not_claim(self):
        s = state([3] * 8, thr=3, pending=1)
        self.assertEqual(comb(s, IDLE)[1], 0)
        self.assertEqual(comb(s, (0, 1, 0, 0, 0, 0, 0))[2], 1)

    def test_priority_zero_and_disabled_sources_never_interrupt(self):
        self.assertEqual(comb(state([0] * 8, pending=0xFF), IDLE)[1], 0)
        self.assertEqual(comb(state([7] * 8, enable=0, pending=0xFF), IDLE)[1], 0)

    def test_source_is_blocked_until_completion(self):
        s = state([1] * 8, in_service=1)
        self.assertEqual((comb(s, (1, 0, 0, 0, 0, 0, 0))[0] >> 35) & 1, 0)
        self.assertEqual(comb(s, (0, 0, 1, 1, 0, 0, 0))[0] >> 43, 0)


class Stats(unittest.TestCase):
    def test_wilson(self):
        lo, hi = wilson(0, 100)
        self.assertEqual(lo, 0)
        self.assertAlmostEqual(hi, 0.0370, places=4)
        self.assertEqual(wilson(3, 10, population=10), (0.3, 0.3))

    def test_sample_size(self):
        self.assertEqual(sample_size(10 ** 9, 0.01), 9604)
        self.assertLessEqual(sample_size(500, 0.01), 500)


class Campaigns(unittest.TestCase):
    def test_deterministic(self):
        self.assertEqual(Campaign("parity", faults=300).run(), Campaign("parity", faults=300).run())

    def test_sample_has_no_duplicates(self):
        faults, space = Campaign("tmr", faults=5000).fault_list()
        self.assertEqual(len(set(faults)), 5000)
        self.assertEqual(space, 153 * 246)

    def test_expected_behaviour_of_each_protection(self):
        r = {p: Campaign(p, faults=2000).run() for p in ("none", "parity", "tmr", "lockstep")}
        self.assertGreater(r["none"]["outcomes"]["silent_failure"], 0)
        self.assertEqual(r["none"]["detection_coverage"], 0)
        self.assertEqual(r["parity"]["outcomes"]["silent_failure"], 0)
        self.assertEqual(r["tmr"]["outcomes"]["detected_failure"], 0)
        self.assertEqual(r["tmr"]["outcomes"]["silent_failure"], 0)
        self.assertGreater(r["lockstep"]["outcomes"]["latent"], 0)

    def test_parity_misses_double_flips(self):
        r = Campaign("parity", "mbu2", faults=2000).run()
        self.assertGreater(r["outcomes"]["silent_failure"], 0)

    def test_sampled_interval_contains_the_exhaustive_rate(self):
        exact = Campaign("none").run()
        self.assertTrue(exact["exhaustive"])
        lo, hi = Campaign("none", faults=3000, confidence=0.999).run()["silent_failure_interval"]
        self.assertLessEqual(lo, exact["silent_failure_rate"])
        self.assertGreaterEqual(hi, exact["silent_failure_rate"])


class Receipts(unittest.TestCase):
    def setUp(self):
        self.r = Campaign("parity", faults=200).run()

    def test_reexecution_and_tampering(self):
        self.assertEqual(receipt.check(self.r, receipt.statement(self.r)), [])
        bad = copy.deepcopy(self.r)
        bad["outcomes"]["masked"] += 1
        self.assertTrue(receipt.check(bad))
        self.assertIn("receipt does not match the result", receipt.check(bad, receipt.statement(self.r)))

    def test_signature(self):
        try:
            import cryptography  # noqa: F401
        except ImportError:
            self.skipTest("cryptography not installed")
        private, public = receipt.generate_key()
        env = receipt.sign(receipt.statement(self.r), private)
        self.assertEqual(receipt.open_envelope(env, public), receipt.statement(self.r))
        with self.assertRaises(ValueError):
            receipt.open_envelope(env, receipt.generate_key()[1])
        env["payload"] = env["payload"][:-8] + "AAAAAAA="
        with self.assertRaises(ValueError):
            receipt.open_envelope(env, public)


@unittest.skipUnless(shutil.which("iverilog"), "Icarus Verilog not installed")
class Rtl(unittest.TestCase):
    def test_model_matches_rtl(self):
        for prot in ("none", "parity", "tmr", "lockstep"):
            for fm in ("sbu", "mbu2"):
                with self.subTest(prot=prot, fm=fm):
                    n, bad = cosim(prot, fm, 300)
                    self.assertEqual((n, bad), (300, []))


if __name__ == "__main__":
    unittest.main()
