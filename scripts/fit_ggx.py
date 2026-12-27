#!/usr/bin/env python3
"""Regenerate the two GGX energy-loss fits. No scene, images or artist adjustment."""
import numpy as np


def smith_loss(alpha, cosine, count=16384):
    # Integrate a unit-Fresnel white furnace. The cap parameterization of the
    # GGX visible normal distribution leaves only Smith G2/G1 in the integrand.
    u = (np.arange(count) + .5) / count
    phi = np.arange(count) * np.pi * (3 - np.sqrt(5))
    v = cosine[:, None]
    sine = np.sqrt(1 - v*v)
    z_view = v / np.hypot(v, alpha*sine)
    z = 1 - (1+z_view)*u
    x = np.sqrt(1-z*z)*np.cos(phi) + np.sqrt(1-z_view*z_view)
    y = np.sqrt(1-z*z)*np.sin(phi)
    z += z_view
    length2 = (x*x+y*y)*alpha**2 + z*z
    light = np.maximum(0, 2*(sine*x*alpha+v*z)*z/length2-v)
    ratio = (1+1/z_view)*light / (light/z_view + np.sqrt(alpha**2+(1-alpha**2)*light**2) + 1e-14)
    return 1 - ratio.mean(axis=1)


if __name__ == "__main__":
    angles = np.linspace(.005, 1, 80)
    alpha, cosine = np.meshgrid(np.linspace(0, 1, 41), angles, indexing="ij")
    loss = np.array([smith_loss(a, angles) for a in alpha[:, 0]])
    q = alpha/(alpha+cosine)
    basis = [q*(1-q)*q**i*alpha**j for i in range(4) for j in range(4)]
    basis.append(alpha*cosine*np.log1p(1/cosine))
    average = np.trapezoid(2*cosine*loss, cosine, axis=1)
    for matrix, expected in [(np.column_stack([p.ravel() for p in basis]), loss.ravel()),
                            (alpha[:, :1]**np.arange(1, 6), average)]:
        fit = np.linalg.lstsq(matrix, expected, rcond=None)[0]
        print("Coefficients", fit.round(5), "maximum residual", max(abs(matrix@fit-expected)))
