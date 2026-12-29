"""WIND-23 post-processing limits per 1,800-frame launch, in milliseconds."""
from statistics import median

P50_LIMIT = 0.700
P95_LIMIT = 1.100


def post_median(samples):
    # Both middle samples count, unlike the nearest-rank P95.
    return float(median(samples))
