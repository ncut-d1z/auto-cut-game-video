"""Independent exact-difference oracle; Python is not a product/CTest dependency.

Usage: python scripts/verify_time_difference.py path/to/time_difference_oracle_driver
The expected result uses Python Fraction and arbitrary-precision integers, without
sharing the C++ limb, division, cancellation, or rounding implementation.
"""

import argparse
import hashlib
import json
import random
import subprocess
import sys
from collections import Counter
from fractions import Fraction
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--seed", type=int, default=20261208)
    parser.add_argument("--random-inputs", type=int, default=12000)
    parser.add_argument("--cancellation-inputs", type=int, default=4000)
    args = parser.parse_args()
    if args.random_inputs < 0 or args.cancellation_inputs < 0:
        parser.error("Input counts must be nonnegative.")
    driver = args.driver.resolve(strict=True)
    rng = random.Random(args.seed)
    low, high, largest = -(1 << 63), (1 << 63) - 1, (1 << 31) - 1
    special_ticks = [low, low + 1, -90000, -1, 0, 1, 48000, 90000, high - 1, high]
    special_factors = [1, 2, 3, 1000, 1001, 30000, 48000, 90000, largest - 2, largest - 1, largest]
    commands, expected = [], []
    categories = Counter()

    def expected_value(values, mode):
        a, an, ad, b, bn, bd, dn, dd = values
        if mode not in range(5) or any(value <= 0 for value in (an, ad, bn, bd, dn, dd)):
            return "E"
        exact = (Fraction(a * an, ad) - Fraction(b * bn, bd)) / Fraction(dn, dd)
        quotient, remainder = divmod(abs(exact.numerator), exact.denominator)
        sign = -1 if exact < 0 else 1
        if mode == 0:
            rounded = sign * quotient
        elif mode == 1:
            rounded = exact.numerator // exact.denominator
        elif mode == 2:
            rounded = -((-exact.numerator) // exact.denominator)
        elif mode == 3:
            rounded = sign * (quotient + (2 * remainder >= exact.denominator))
        else:
            if remainder:
                return "E"
            rounded = exact.numerator // exact.denominator
        return f"V {rounded} {dn} {dd}" if low <= rounded <= high else "E"

    def add(values, category, modes=range(5)):
        for mode in modes:
            commands.append(" ".join(map(str, (*values, mode))))
            expected.append(expected_value(values, mode))
            categories[category] += 1

    def ticks():
        return rng.choice(special_ticks) if rng.randrange(3) == 0 else rng.randint(low, high)

    def factor():
        return rng.choice(special_factors) if rng.randrange(3) == 0 else rng.randint(1, largest)

    # Full-range independent inputs, including large three-factor denominators.
    for _ in range(args.random_inputs):
        add((ticks(), factor(), factor(), ticks(), factor(), factor(), factor(), factor()), "full_range")

    # Nearby source times force cancellation of wide intermediates; a separate
    # cohort has equivalent unreduced time bases and exact cancellation.
    for index in range(args.cancellation_inputs):
        a = ticks()
        b = min(high, max(low, a + rng.randint(-16, 16)))
        n, d = factor(), factor()
        if index % 2:
            add((a, n, d, b, n, d, factor(), factor()), "nearby_cancellation")
        else:
            multiplier = rng.randint(1, 32767)
            n, d = rng.randint(1, largest // multiplier), rng.randint(1, largest // multiplier)
            add((a, n, d, a, n * multiplier, d * multiplier, factor(), factor()), "equivalent_cancellation")

    # Cross-sign extrema and every exact zero/nonzero sign combination.
    bases = [(1, 1), (1, largest), (largest, 1), (largest, largest),
             (largest, largest - 1), (largest - 2, largest - 3)]
    for a in (low, -1, 0, 1, high):
        for b in (low, -1, 0, 1, high):
            for an, ad in bases:
                for bn, bd in bases:
                    for dn, dd in bases:
                        add((a, an, ad, b, bn, bd, dn, dd), "extreme_grid")

    # Tiny signed fractions around both int64 boundaries exercise rounding
    # into the range as well as an increment that crosses its last valid tick.
    for a in (low, low + 1, high - 1, high):
        for b in (-2, -1, 1, 2):
            for denominator in (2, 3, largest):
                add((a, 1, 1, b, 1, denominator, 1, 1), "rounded_range_boundary")

    for position in (1, 2, 4, 5, 6, 7):
        for invalid in (0, -1, -(1 << 31)):
            values = [0, 1, 1, 0, 1, 1, 1, 1]
            values[position] = invalid
            add(tuple(values), "invalid_time_base")
    add((high, largest, 1, high, largest, 1, 1, 1), "invalid_rounding", (-1, 5, 99))

    input_text = "\n".join(commands) + "\n"
    completed = subprocess.run([str(driver)], input=input_text, text=True, capture_output=True,
                               check=True, timeout=180)
    actual = completed.stdout.splitlines()
    if len(actual) != len(expected):
        raise AssertionError(("Wrong output count", len(actual), len(expected), completed.stderr))
    for index, (observed, wanted) in enumerate(zip(actual, expected)):
        if observed != wanted:
            raise AssertionError((index, commands[index], observed, wanted))
    canonical_result = "\n".join(actual) + "\n"
    summary = {
        "seed": args.seed,
        "cases_by_category": dict(sorted(categories.items())),
        "total_cases": len(commands),
        "mismatches": 0,
        "oracle": "Python fractions.Fraction with arbitrary-precision integers",
        "python": sys.version.split()[0],
        "driver_sha256": hashlib.sha256(driver.read_bytes()).hexdigest(),
        "input_sha256": hashlib.sha256(input_text.encode("utf-8")).hexdigest(),
        "result_sha256": hashlib.sha256(canonical_result.encode("utf-8")).hexdigest(),
    }
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
