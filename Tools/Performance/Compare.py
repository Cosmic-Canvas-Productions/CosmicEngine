"""Calibrate once, compare matched series, then confirm any material slowdown."""
import argparse
from pathlib import Path
import sys
from measurements import calibrate, compare, load, save, write_verdict


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    steps = parser.add_subparsers(dest="action", required=True)
    freeze = steps.add_parser("calibrate", help="Build a policy from repeatability trials")
    freeze.add_argument("series", type=Path)
    freeze.add_argument("limits", type=Path)
    check = steps.add_parser("compare", help="Return 0 within, 2 repeat, 3 blocked, 4 failed or 5 inconclusive")
    check.add_argument("series", type=Path)
    check.add_argument("policy", type=Path)
    check.add_argument("--repeat", type=Path)
    for step in (freeze, check):
        step.add_argument("output", type=Path, help="New JSON file")
    args = parser.parse_args()
    try:
        if args.action == "calibrate":
            result = calibrate(load(args.series), load(args.limits))
            save(args.output, result)
            print(f"Policy {args.output} for {result['workload']} recorded.")
            return 0
        result = compare(load(args.series), load(args.policy), load(args.repeat) if args.repeat else None)
        for group in ("initial", "confirmation"):
            for name, row in result.get(group, {}).get("metrics", {}).items():
                print(f"{group} {name}  paired change {row['pairedDelta']:+.6g}  "
                      f"allowance {row['allowance']:.6g}  {'repeat' if row['exceeds'] else 'within'}")
        return write_verdict(args.output, result)
    except (OSError, KeyError, TypeError, ValueError, AttributeError) as error:
        print(f"Inconclusive: {error}", file=sys.stderr)
        return 5


if __name__ == "__main__":
    sys.exit(main())
