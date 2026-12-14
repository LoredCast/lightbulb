#!/usr/bin/env python3
"""Generate a LUMIX Real Time LUT from V-Log/V-Gamut to LogC3/AWG3 EI 800.

Panasonic V-Log/V-Gamut Reference Manual, sections 3 and 4
https://pro-av.panasonic.net/en/products/cinema_cameras/previous_models/pdf/VARICAM_V-Log_V-Gamut.pdf
ARRI ALEXA Log C Curve in VFX, Log C v3 exposure values, EI 800 and matrices
https://www.arri.com/resource/blob/31918/66f56e6abb6e5b6553929edf9aa7483e/2017-03-alexa-logc-curve-in-vfx-data.pdf

The output encodes the input scene exposure. It cannot change the camera's
sensor response, clip metadata or native dynamic range.
"""
from math import log10
from pathlib import Path
import argparse

VGAMUT_TO_XYZ = ((.679644, .152211, .118600),
                 (.260686, .774894, -.035580),
                 (-.009310, -.004612, 1.102980))
XYZ_TO_AWG3 = ((1.789066, -.482534, -.200076),
               (-.639849, 1.396400, .194432),
               (-.041532, .082335, .878868))


def linear(v):
    return (v - .125) / 5.6 if v < .181 else 10 ** ((v - .598206) / .241514) - .00873


def logc3(x):
    if x <= .010591:
        return 5.367655 * x + .092809
    return .247190 * log10(5.555556 * x + .052272) + .385537


def apply(matrix, rgb):
    return tuple(sum(a*b for a, b in zip(row, rgb)) for row in matrix)


def convert(rgb):
    xyz = apply(VGAMUT_TO_XYZ, tuple(map(linear, rgb)))
    # Keep signed linear values through both matrices. Limit encoded output only.
    return tuple(min(1., max(0., logc3(x))) for x in apply(XYZ_TO_AWG3, xyz))


def write_cube(path):
    with path.open("w", encoding="ascii", newline="\n") as out:
        out.write("#LUMIXPHOTOSTYLE VLOG\nLUT_3D_SIZE 33\n")
        for b in range(33):
            for g in range(33):
                for r in range(33):
                    out.write("%.6f %.6f %.6f\n" % convert((r/32, g/32, b/32)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    write_cube(parser.parse_args().output)
