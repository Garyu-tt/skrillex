"""Offline regression for the real-kernel workflow's package selection.

Run with python3 tests/test_linux_package_discovery.py on a Bash/awk host.
No apt commands, downloads, privileges, or guest execution are needed.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


WORKFLOW = Path(__file__).resolve().parents[1] / ".github/workflows/linux-real-replay.yml"
PACKAGE = "linux-image-6.8.0-1-generic"
VERSION = "6.8.0-1.1"
TAIL = "  irrelevant metadata\n" * 100_000


def selection_script():
    lines = [line.strip() for line in WORKFLOW.read_text(encoding="utf-8").splitlines()]
    starts = [i for i, line in enumerate(lines) if line.startswith("package=$(apt-cache depends ")]
    ends = [i for i, line in enumerate(lines) if line == 'apt-get download "$package=$version"']
    if len(starts) != 1 or len(ends) != 1 or starts[0] >= ends[0]:
        raise AssertionError("package selection changed; update offline fixture")
    return "\n".join(lines[starts[0]:ends[0]])


class PackageDiscoveryTest(unittest.TestCase):
    def run_selection(self, depends, policy, depends_status=0, policy_status=0):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "depends").write_text(depends, encoding="utf-8")
            (root / "policy").write_text(policy, encoding="utf-8")
            env = dict(os.environ, DEPENDS_STATUS=str(depends_status),
                       POLICY_STATUS=str(policy_status), EXPECTED_PACKAGE=PACKAGE)
            fake_apt = r'''
apt-cache() {
    case "$*" in
        'depends --important linux-image-virtual') cat depends || return "$?"; return "$DEPENDS_STATUS" ;;
        "policy $EXPECTED_PACKAGE") cat policy || return "$?"; return "$POLICY_STATUS" ;;
        *) printf 'unexpected apt-cache arguments\n' >&2; return 99 ;;
    esac
}
'''
            script = ("set -euo pipefail\n" + fake_apt + selection_script()
                      + '\nprintf "%s\\n%s\\n" "$package" "$version"\n')
            return subprocess.run(["bash", "-c", script], cwd=root, env=env,
                                  capture_output=True, text=True, timeout=15)

    def test_first_match_and_complete_drain(self):
        result = self.run_selection(f"  Depends: {PACKAGE}\n" + TAIL
                                    + "  Depends: linux-image-6.9.0-1-generic\n",
                                    f"  Candidate: {VERSION}\n" + TAIL + "  Candidate: 99\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, f"{PACKAGE}\n{VERSION}\n")

    def test_missing_or_unavailable_selection(self):
        for depends, policy in [(TAIL, f"Candidate: {VERSION}\n"),
                                (f"Depends: {PACKAGE}\n", TAIL),
                                (f"Depends: {PACKAGE}\n", "Candidate: (none)\n")]:
            with self.subTest(depends=depends[:80], policy=policy[:80]):
                result = self.run_selection(depends, policy)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, "")

    def test_producer_failure_after_match(self):
        for depends_status, policy_status in [(7, 0), (0, 9)]:
            with self.subTest(depends_status=depends_status, policy_status=policy_status):
                result = self.run_selection(f"Depends: {PACKAGE}\n" + TAIL,
                                            f"Candidate: {VERSION}\n" + TAIL,
                                            depends_status, policy_status)
                self.assertEqual(result.returncode, depends_status or policy_status, result.stderr)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
