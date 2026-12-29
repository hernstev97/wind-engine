"""Reconcile disjoint WIND-29 timestamp intervals before ranking any launch."""
import numpy as np

from verify_gpu import check

FOG_P95_LIMIT = .8


def partition(gpu, parts, fog, enabled):
    """Return nearest-rank fog P95. Disabled fog must cost exactly zero."""
    intervals = np.asarray([*parts, fog])
    total = np.asarray(gpu)
    check(intervals.shape == (len(parts)+1, 1800) and total.shape == (1800,) and
          np.isfinite(intervals).all() and np.all(intervals >= 0) and
          np.all(total > 0) and np.allclose(intervals.sum(0), total, rtol=0, atol=1e-8),
          "GPU timestamps do not account for the entire frame")
    values = intervals[-1]
    check(np.all(values > 0) if enabled else np.all(values == 0), "Invalid fog timing")
    return float(np.sort(values)[1709])
