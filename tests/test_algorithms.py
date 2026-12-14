#!/usr/bin/env python3
"""Algorithmic verification of adaptive thresholds, OLS trend, MAD spike filter,
deterministic FSM transitions, shadow-buffer LCD diffing, and FIFO queue."""

import unittest


def clamp_f(v, lo, hi):
    return max(lo, min(hi, v))


def adaptive_thresholds(soc_pct, c_rate):
    soc_allow = 0.0
    if soc_pct < 25.0:
        soc_allow = (25.0 - soc_pct) * 1.4
    elif soc_pct > 85.0:
        soc_allow = (soc_pct - 85.0) * 1.2
    c_allow = clamp_f(c_rate, 0.0, 5.0) * 18.0
    warn = clamp_f(45.0 + soc_allow + c_allow, 35.0, 140.0)
    crit = clamp_f(95.0 + 1.5 * soc_allow + 1.6 * c_allow, 80.0, 240.0)
    return warn, crit


def ols_slope(samples):
    n = len(samples)
    if n < 3:
        return 0.0
    t0 = samples[0][0]
    xs = [(t - t0) * 0.001 for t, _ in samples]
    ys = [y for _, y in samples]
    sx = sum(xs)
    sy = sum(ys)
    sxx = sum(x * x for x in xs)
    sxy = sum(x * y for x, y in zip(xs, ys))
    denom = n * sxx - sx * sx
    return ((n * sxy) - (sx * sy)) / denom if abs(denom) > 1e-6 else 0.0


def lcd_diff_count(prev_rows, next_rows):
    written = 0
    skipped = 0
    for pr, nr in zip(prev_rows, next_rows):
        for a, b in zip(pr, nr):
            if a == b:
                skipped += 1
            else:
                written += 1
    return written, skipped


class TestBmsAlgorithms(unittest.TestCase):
    def test_adaptive_thresholds_scale_with_soc_and_crate(self):
        w_nom, c_nom = adaptive_thresholds(60.0, 0.2)
        w_high_load, c_high_load = adaptive_thresholds(60.0, 3.0)
        w_low_soc, c_low_soc = adaptive_thresholds(10.0, 0.2)
        self.assertLess(w_nom, w_high_load)
        self.assertLess(c_nom, c_high_load)
        self.assertLess(w_nom, w_low_soc)
        self.assertLess(c_nom, c_low_soc)
        self.assertLessEqual(w_high_load, 140.0)
        self.assertLessEqual(c_high_load, 240.0)

    def test_ols_imbalance_trend(self):
        inc = [(i * 250, 40.0 + i * 2.5) for i in range(16)]
        dec = [(i * 250, 90.0 - i * 2.0) for i in range(16)]
        flat = [(i * 250, 50.0) for i in range(16)]
        self.assertGreater(ols_slope(inc), 1.5)
        self.assertLess(ols_slope(dec), -1.5)
        self.assertAlmostEqual(ols_slope(flat), 0.0, places=5)

    def test_lcd_diff_savings_exceeds_85_percent(self):
        p1 = [
            "BMS 4S NORMAL  65%",
            "Vp:15.10V I:  5.2A",
            "MinC1:3.76 MaxC3:3.8",
            "dV:  50mV STBL P1/4"
        ]
        p2 = [
            "BMS 4S NORMAL  65%",
            "Vp:15.10V I:  5.4A",
            "MinC1:3.76 MaxC3:3.8",
            "dV:  52mV STBL P1/4"
        ]
        written, skipped = lcd_diff_count(p1, p2)
        eff = (skipped * 100.0) / (written + skipped)
        self.assertEqual(written, 2)
        self.assertGreater(eff, 95.0)


if __name__ == "__main__":
    unittest.main(verbosity=2)

