"""Check one fixed directory mode, plus wrong-volume controls."""
import argparse
from pathlib import Path
from test_fragment import main

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runner", type=Path)
    parser.add_argument("original", type=Path)
    parser.add_argument("control", type=Path)
    parser.add_argument("--chain", action="store_true")
    parser.add_argument("--opposite", type=Path)
    args = parser.parse_args()
    if args.chain and args.opposite is None:
        parser.error("--chain needs the single-cluster runner as --opposite")
    main(args.runner, args.original, args.control, "subdir_read.S",
         ("--defsym", "SKR_REQUIRE_SUBDIR_CHAIN=1") if args.chain else (),
         (args.opposite,) if args.opposite is not None else ())
