"""Run the fixed subdirectory probe against its volume and the original control."""
from pathlib import Path
import sys
from test_fragment import main

if __name__ == "__main__":
    runner, original, control = map(Path, sys.argv[1:])
    main(runner, original, control, "subdir_read.S")
