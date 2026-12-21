# Historical timing and budget checks before G12

The largest observed difference occurred **before the Xorg supervisor response**. From paired sample 261 through the six manifest lines, G11 accumulated 4,106,077,716 more instructions, 567,733 more calls and 7,696.821 additional runner seconds than G10. By help completion, 90.25% of that instruction difference was already present. From manifests to the independent post-client boundary, G11 used 71,998,425 fewer instructions and 176.329 fewer wall seconds, with 2,671 more calls.

| Segment | G11 minus G10 retired | Extra runner seconds | Extra presentations |
| --- | ---: | ---: | ---: |
| Pair 261 before first primary to verified prompt | 1,584,817,203 | 2,969.217 | 5,606 |
| Prompt to Xorg help completion | 2,121,101,969 | 3,973.143 | 7,531 |
| Help to six manifest lines | 400,158,544 | 754.460 | 1,310 |

Coverage gaps and concurrent work matter. Even from G11's retained readiness-begin cut to help alone, the measured 3,185,572,939 instructions exceeded G10's entire prompt-to-help interval by 1,928,989,918. A prompt or completed command may have existed well before observation. These differences cannot isolate a function, graphics cost, link interruption or recoverable delay. G10 and G11 share Native18. Their diagnostic options and status-query patterns differed.

## Planning with the existing limits

Have the reviewed checks and operator available around 50 minutes after launch, then around minutes 90–100. G07 to G09 first retained prompts fell between 51:08 and 53:28. Precheck exact wrapped echoes offline before launch. The G11 setup-seal to unchanged-prefix recheck spanned 378.864 wall seconds, 200,075,775 retired and 27,709 calls. If exactly that much work could be avoided with the rest unchanged, the final column's instruction margin at the G11 client would move from −53,939,689 to +146,136,086. This is sensitivity arithmetic. Keep all identity, response, ordering, freshness, signal and timeout checks. A cursor or primary update never proves READY.

| Verified cut | G10 observed | G11 observed | Comparison wall cut | Comparison calls | Comparison retired |
| --- | ---: | ---: | ---: | ---: | ---: |
| Driver prompt | 0:52:45 | 1:42:17 | 2:12:31 | 569,468 | 3,715,919,362 |
| Help and prompt | 1:32:22 | 3:28:18 | 3:58:33 | 1,018,383 | 7,093,604,352 |
| Six manifests | 1:39:22 | 3:47:47 | 4:15:05 | 1,098,470 | 7,621,862,729 |
| Dispatch | 2:11:23 | 4:18:44 | 4:47:06 | 1,217,563 | 8,622,373,251 |
| Xorg READY | 3:04:20 | 5:10:39 | 5:40:03 | 1,425,776 | 10,223,106,395 |
| Separate post-client cut | 3:49:55 | 5:55:24 | 6:25:38 | 1,596,531 | 11,591,812,846 |

Each comparison cut subtracts the larger **whole** observed interval from that stage to the separate post-client cut, per counter, then the G10 last flush allowance. Start with 12 billion instructions, 1,650,000 calls and 24,000 wall seconds. The resource-specific maxima may describe different runs. For flush 1,657 use the upper paired counts at G10 pair 1002, and independently the end of the UTC second in which that flush was visible. Times above are wall offsets truncated to whole seconds. A negative signed difference means that historical allowance no longer fits. The calculation grants no authority to send, stop, repeat or extend anything.

G10's first post-client flush lay 336,142,145–344,147,679 instructions and 715.325–731.482 runner seconds after the boundary. The last lay 400,179,840–408,187,154 instructions and 848.286–865.252 runner seconds later. In G11 **no primary followed** in 354,247,465 retired, 43,755 calls and 750.479 runner seconds before the instruction limit. The request closed without a resource. G11 had 88,210 calls and 1,938 wall seconds unused. G10 eventually reached the call ceiling with 939,153,477 instructions unused. G11's missing event is right-censored. A G10-sized allowance cannot guarantee a resource, capture, pixels, or a deadline. Runner elapsed and wall observation intervals use different endpoints and must stay separate.

## Reproduce

Python 3.9+ with standard library only. Run locally in this directory.

~~~sh
python -IB test_cadence.py
python -IBO test_cadence.py
python -IB cadence.py
python -IB cadence.py --stage client --retired 11645752535 --calls 1518035 --wall-seconds 21325
~~~

The example rounds G11's wall offset up. Supply only counters from the same closed observation and wall seconds since launch. Three-column output uses retired, calls and wall microseconds. The separate pre-Xorg table includes runner nanoseconds. The calculator has no clock or live input.

## Provenance

The file sources.sha256 records public source digests relative to sibling exoboot and skrillex trees. G10 and G11 observations are from 2026-12-21 UTC in their respective Exoboot Native18 evidence directories. G10 cuts.csv pairs 455, 580, 780, 951, 994 and 1002 supply key counter checks. Skrillex p1-g11-console-20261221/summary.json supplies early paired differences. The G11 archive reviewer additionally provided the following aggregate triples, with no underlying logs included.

| G11 paired cut | Retired | Calls | Runner ns |
| --- | ---: | ---: | ---: |
| 495 readiness begin | 3,961,971,102 | 517,402 | 6,483,253,804,037 |
| 1266 cursor | 10,133,016,342 | 1,315,193 | 18,262,783,423,033 |
| 1455 post-client | 11,645,752,535 | 1,518,035 | 21,309,619,091,818 |

The script reproduces arithmetic on supplied aggregates. It never authenticates the underlying observations. Exoboot launch_stock_gpu_g11.sh lines 435–450 set the budgets and independent wall timeout. Skrillex tools/linux/replay_system.c lines 167–241 check both execution limits and handle HALTED. Neither the device runtime nor its limits change.
