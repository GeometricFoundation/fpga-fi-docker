"""Statistics for fault injection campaigns (standard library only)."""
import math
from statistics import NormalDist


def z_value(confidence):
    return NormalDist().inv_cdf(0.5 + confidence / 2)


def sample_size(population, margin, confidence=0.95, p=0.5):
    """Faults needed for a given error margin (Leveugle et al., DATE 2009)."""
    z = z_value(confidence)
    return math.ceil(population / (1 + margin ** 2 * (population - 1) / (z ** 2 * p * (1 - p))))


def wilson(k, n, confidence=0.95, population=None):
    """Wilson score interval. Unlike the normal approximation it stays
    meaningful when k is 0 or n, the usual case for protected designs.
    `population` applies the finite population correction."""
    if n == 0:
        return (0.0, 1.0)
    p = k / n
    if population is not None:
        if n >= population:
            return (p, p)
        n = n * (population - 1) / (population - n)
    z = z_value(confidence)
    d = 1 + z * z / n
    mid = (p + z * z / (2 * n)) / d
    half = z / d * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n))
    return (max(0.0, mid - half), min(1.0, mid + half))
