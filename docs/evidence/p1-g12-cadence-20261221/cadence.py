"""Offline G10/G11 arithmetic only. No clock, process, network or log reader."""
import argparse
import json
from datetime import time
from typing import NamedTuple


class Used(NamedTuple):
    retired: int
    calls: int
    wall_us: int

    def __sub__(self, other):
        return Used(*(a - b for a, b in zip(self, other)))

    def __add__(self, other):
        return Used(*(a + b for a, b in zip(self, other)))


CAP = Used(12_000_000_000, 1_650_000, 24_000_000_000)
STAGES = ("prompt", "help", "manifests", "dispatch", "ready", "client")


def micros(utc):
    t = time.fromisoformat(utc)
    return (t.hour * 3600 + t.minute * 60 + t.second) * 1_000_000 + t.microsecond


def cuts(start, rows):
    result = {}
    prev = Used(0, 0, 0)
    for name, utc, retired, calls in rows:
        current = Used(retired, calls, micros(utc) - micros(start))
        if (name in result or min(current - prev) <= 0 or min(CAP - current) < 0):
            raise ValueError("invalid historical cut")
        result[name] = prev = current
    return result


# Same UTC date. An observation can lag the event and the last paired sample.
G10 = cuts("00:19:34", [
    ("prompt", "01:12:19.102276", 2185051763, 271735),
    ("help", "01:51:56.156430", 3441634784, 427004),
    ("manifests", "01:58:56.787321", 3641733042, 452199),
    ("dispatch", "02:30:57.533291", 4642243564, 575236),
    ("ready", "03:23:54.729342", 6242976708, 776834),
    ("client", "04:09:29.588366", 7611683159, 947589),
    ("stop", "06:10:37", 11060846523, 1650000),
])
G11 = cuts("06:31:32", [
    ("prompt", "08:13:49.430945", 3769859051, 490972),
    ("begin", "08:19:53.546159", 3961971102, 517402),
    ("help", "09:59:50.823592", 7147544041, 939887),
    ("seal", "10:06:13.428889", 7339628114, 965221),
    ("recheck", "10:12:32.293153", 7539703889, 992930),
    ("manifests", "10:19:19.736043", 7747800843, 1019974),
    ("dispatch", "10:50:16.239733", 8716277512, 1139067),
    ("cursor", "11:36:05.683210", 10133016342, 1315193),
    ("ready", "11:42:11.326518", 10301077618, 1348118),
    ("client", "12:26:56.207636", 11645752535, 1518035),
    ("stop", "12:39:14", 12000000000, 1561790),
])


def tail(utc, retired, calls):
    # G10 upper bracketing pair for counters. The published visibility
    # time has only second precision. Allow the rest of that UTC second.
    return Used(retired, calls, micros(utc) + 1_000_000 - micros("00:19:34")) - G10["client"]


FIRST = tail("04:21:49", 7955830838, 990054)     # pair 994
LAST = tail("04:23:50", 8019870313, 1001058)     # pair 1002


def remaining(stage):
    if stage not in STAGES:
        raise ValueError("unmatched stage")
    paths = [run["client"] - run[stage] for run in (G10, G11)]
    return Used(*map(max, zip(*paths)))


def compare(stage, current):
    if any(type(x) is not int for x in current) or min(current) < 0 or min(CAP - current) < 0:
        raise ValueError("counts must be integers within the unchanged caps")
    needed = remaining(stage) + LAST
    return {
        "stage": stage, "units": Used._fields, "used": current, "left": CAP - current,
        "historical_requirement": needed, "historical_cut": CAP - needed,
        "signed_difference": CAP - current - needed, "predictive_bound": False,
    }


def report():
    early = ["primary_to_prompt", "prompt_to_help", "help_to_manifests"]
    # Measured runner elapsed times, independent of UTC observation clocks.
    ns10 = (185602295971, 2387113697787, 416336313383)
    ns11 = (3154819769005, 6360256448198, 1170796644918)
    gap = G11["client"] - G10["client"]
    to_manifests = G11["manifests"] - G10["manifests"]
    short = G11["stop"] - G11["client"]
    recheck = G11["recheck"] - G11["seal"]
    frames10 = (44, 741, 229)
    frames11 = (5650, 8272, 1539)
    # First segment on each side independently references pair 261.
    before10 = (96047222, 12652)
    before11 = (1680864425, 231847)
    before = tuple(b-a for a, b in zip(before10, before11))
    early_gaps = [before] + [
        ((G11[b] - G11[a]) - (G10[b] - G10[a]))[:2]
        for a, b in (("prompt", "help"), ("help", "manifests"))
    ]
    pre = {name: (*early_gaps[i], ns11[i]-ns10[i], frames11[i]-frames10[i])
           for i, name in enumerate(early)}
    pre["sum"] = tuple(map(sum, zip(*pre.values())))
    return {
        "schema": "g10-g11-cadence-v1", "predictive_bound": False,
        "pre_xorg_columns": ["retired", "calls", "runner_ns", "paired_presentations"],
        "pre_xorg_g11_minus_g10": pre,
        "columns": Used._fields, "caps": CAP,
        "stages": {s: {"g10": G10[s], "g11": G11[s],
                       "historical_cut": CAP - remaining(s) - LAST,
                       "g11_signed_difference": CAP - G11[s] - remaining(s) - LAST}
                   for s in STAGES},
        "manifests_to_client_g11_minus_g10": gap - to_manifests,
        "g11_begin_to_help": G11["help"] - G11["begin"],
        "g11_begin_to_help_minus_g10_prompt_to_help": (G11["help"] - G11["begin"])
                                                   - (G10["help"] - G10["prompt"]),
        "g11_seal_to_recheck": recheck,
        "g11_cursor_to_ready": G11["ready"] - G11["cursor"],
        "g10_observed_first": FIRST, "g10_observed_last": LAST,
        "g11_tail_without_resource": short,
        "g11_tail_minus_g10_first": short - FIRST,
        "g11_tail_runner_ns": 22060097618511 - 21309619091818,
        "g10_first_tail_bracket_runner_ms": [715325, 731482],
        "g10_last_tail_bracket_runner_ms": [848286, 865252],
        "g11_unused_at_stop": CAP - G11["stop"],
        "g10_unused_at_stop": CAP - G10["stop"],
        "hypothetical_one_recheck_less_margin_at_client": CAP - G11["client"] - LAST + recheck,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", choices=STAGES)
    for option in ("retired", "calls", "wall-seconds"):
        parser.add_argument("--" + option, type=int)
    args = parser.parse_args()
    if all(v is None for v in vars(args).values()):
        data = report()
    elif any(v is None for v in vars(args).values()):
        parser.error("supply stage, retired, calls and wall-seconds together")
    else:
        try:
            data = compare(args.stage, Used(args.retired, args.calls, args.wall_seconds * 1_000_000))
        except ValueError as exc:
            parser.error(str(exc))
    print(json.dumps(data, sort_keys=True, indent=2))


if __name__ == "__main__":
    main()
