#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Coverage matrix from ISA lab results: by profile, the backlog by family, and
a regression gate against a committed baseline.

  report.py --out matrix.md [--baseline base.tsv] [--write-baseline] results.tsv...
Exit status 1 when a form recorded as matching in the baseline no longer does.
"""
import argparse, collections, csv, re, sys

SYSTEM = set("""clts invd wbinvd wbnoinvd lgdt lidt lldt ltr sgdt sidt sldt str smsw lmsw invlpg invlpga
invpcid invept invvpid vmcall vmclear vmlaunch vmresume vmptrld vmptrst vmread vmwrite vmxoff vmxon vmfunc
vmrun vmmcall vmload vmsave stgi clgi skinit monitor mwait swapgs rdmsr wrmsr rdpmc hlt cli sti in out ins
outs iret iretw iretq sysret sysretd sysretq sysexit sysexitd sysexitq sysenter syscall int int1 int3 into
lar lsl verr verw lfs lgs lss xsetbv xgetbv xsaves xsaves64 xrstors xrstors64 encls enclu enclv rsm
clac stac wrussd wrussq wrssd wrssq clrssbsy setssbsy saveprevssp rstorssp incsspd incsspq rdsspd rdsspq
tdcall seamcall seamret seamops uiret senduipi stui clui testui retf retfw retfq ljmp lcall pconfig
serialize hreset vmgexit rmpadjust rmpupdate psmash pvalidate mcommit getsec""".split())
V2 = set("""cmpxchg16b lahf sahf popcnt addsubpd addsubps haddpd haddps hsubpd hsubps lddqu movddup movshdup
movsldup fisttp pabsb pabsw pabsd palignr phaddw phaddd phaddsw phsubw phsubd phsubsw pmaddubsw pmulhrsw
pshufb psignb psignw psignd blendpd blendps blendvpd blendvps dppd dpps extractps insertps movntdqa mpsadbw
packusdw pblendvb pblendw pcmpeqq pextrb pextrd pextrq phminposuw pinsrb pinsrd pinsrq pmaxsb pmaxsd pmaxud
pmaxuw pminsb pminsd pminud pminuw pmovsxbw pmovsxbd pmovsxbq pmovsxwd pmovsxwq pmovsxdq pmovzxbw pmovzxbd
pmovzxbq pmovzxwd pmovzxwq pmovzxdq pmuldq pmulld ptest roundpd roundps roundsd roundss crc32 pcmpestri
pcmpestrm pcmpistri pcmpistrm pcmpgtq pcmpestriq pcmpestrmq""".split())
V3 = set("movbe lzcnt tzcnt xsave xsave64 xrstor xrstor64".split())
EXTENSION = set("""aesdec aesdeclast aesenc aesenclast aesimc aeskeygenassist pclmulqdq sha1msg1 sha1msg2
sha1nexte sha1rnds4 sha256msg1 sha256msg2 sha256rnds2 rdrand rdseed adcx adox gf2p8affineinvqb
gf2p8affineqb gf2p8mulb clflushopt clwb rdfsbase rdgsbase wrfsbase wrgsbase rdpid rdpkru wrpkru rdtscp
prefetchw prefetchwt1 movdiri movdir64b cldemote umonitor umwait tpause ptwrite bndcl bndcn bndcu bndmk
bndmov bndldx bndstx xbegin xend xabort xtest xsavec xsavec64 xsaveopt xsaveopt64 endbr32 endbr64
prefetchit0 prefetchit1 prefetchrst2 enqcmd enqcmds wrmsrns rdmsrlist wrmsrlist cmpbexadd aadd aand aor axor""".split())


def family(name):
    m = name.split()[-1]
    for pattern, label in (
            (r"^(j[a-z]+|call|callw|jmpw|ret|retw|loop.*|enter.*|leave.*)$", "control transfer"),
            (r"^(push|pop)", "stack"), (r"^f", "x87"), (r"^(rcl|rcr|rol|ror|shl|shr|sar|shld|shrd)$", "shift/rotate"),
            (r"^(movs|cmps|stos|lods|scas|ins|outs|xlat)$", "string"),
            (r"^(stc|clc|cmc|std|cld|lahf|sahf|pushf.*|popf.*)$", "flags"),
            (r"^(cmpxchg.*|xadd|xchg)$", "atomic"), (r"^(bt|bts|btr|btc|bsf|bsr|bswap|popcnt|lzcnt|tzcnt|crc32)$", "bit"),
            (r"^(add|or|adc|sbb|and|sub|xor|cmp|test|inc|dec|neg|not|mul|imul|div|idiv|lea)$", "integer"),
            (r"^(mov|movsx|movzx|movsxd|movbe|movnti|cmov.*|set.*|movabs)$", "data move"),
            (r"^(nop|prefetch.*|pause|[lsm]fence|clflush.*|endbr.*|ud.*|cpuid|rd.*)$", "hint/misc"),
            (r"(ps|pd|ss|sd)$|^(cvt|u?comis)", "SSE float"), (r"^p|^(mov|unpck|shuf|pack|mask|lddqu|emms)", "SIMD integer/move")):
        if re.search(pattern, m):
            return label
    return "other"


def profile(row):
    name = row["mnemonic"].split()[-1]
    if row["space"] == "vex":
        return "x86-64-v3"
    if row["space"] == "evex":
        return "x86-64-v4"
    if name in SYSTEM or re.search(r"(^|,)(cr|dr|seg)(,|$)", row["operands"]):
        return "system"
    if name in V2:
        return "x86-64-v2"
    if name in V3:
        return "x86-64-v3"
    if name in EXTENSION:
        return "other extensions"
    return "x86-64-v1"


def status(row):
    v = row["verdict"].split(":")[0].split("+")[0]
    if row["cpu"] == "ud":
        return "not on test CPU"
    return {"match": "verified", "fault-only": "faults only", "accepted-unverified": "accepted, not comparable",
            "mismatch": "WRONG", "refused": "WRONG", "crash": "CRASH"}.get(v, v)


def key(row):
    return "|".join(row[k] for k in ("space", "map", "opcode", "prefix", "w", "l", "mnemonic", "operands", "variant"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--baseline")
    ap.add_argument("--write-baseline", action="store_true")
    ap.add_argument("results", nargs="+")
    args = ap.parse_args()
    rows = [r for path in args.results for r in csv.DictReader(open(path), delimiter="\t")]
    order = ["x86-64-v1", "x86-64-v2", "x86-64-v3", "x86-64-v4", "system", "other extensions"]
    cols = ["verified", "faults only", "accepted, not comparable", "WRONG", "CRASH", "missing"]
    table = collections.defaultdict(collections.Counter)
    addr = collections.defaultdict(collections.Counter)
    backlog = collections.defaultdict(lambda: collections.defaultdict(list))
    for r in rows:
        s = status(r)
        if s == "not on test CPU":
            continue
        p = profile(r)
        if r["variant"] == "base":
            table[p][s] += 1
            if s in ("missing", "WRONG", "CRASH"):
                backlog[p][family(r["mnemonic"])].append(f"{r['mnemonic']} {r['operands']}".replace(" -", ""))
        else:
            addr[r["variant"]][s] += 1
    text = ["# Skrillex ISA lab matrix", "",
            "Generated by tools/isa/lab/report.py from hardware-checked results. Do not edit.",
            "Forms come from binutils enumeration of the legacy, VEX and EVEX spaces; \"verified\" means the",
            "Skrillex reference runner matched a real x86-64 CPU on every input for that exact encoding.", "",
            "| Profile | forms | " + " | ".join(cols) + " |", "|" + "---|" * (len(cols) + 2)]
    for p in order:
        total = sum(table[p].values())
        if total:
            text.append(f"| {p} | {total} | " + " | ".join(str(table[p][c]) for c in cols) + " |")
    text += ["", "## Addressing and register variants of memory and register forms", "",
             "| Variant | forms | " + " | ".join(cols) + " |", "|" + "---|" * (len(cols) + 2)]
    for v, c in sorted(addr.items()):
        text.append(f"| {v} | {sum(c.values())} | " + " | ".join(str(c[x]) for x in cols) + " |")
    text += ["", "## Backlog (base forms missing or wrong), by profile and family", ""]
    for p in order:
        if p in ("x86-64-v3", "x86-64-v4"):
            names = collections.Counter(x.split()[0] for f in backlog[p].values() for x in f)
            if names:
                text += [f"### {p}: {sum(names.values())} forms, {len(names)} mnemonics", "",
                         " ".join(sorted(names)), ""]
            continue
        for f, items in sorted(backlog[p].items(), key=lambda kv: -len(kv[1])):
            text += [f"### {p} / {f} ({len(items)})", "", "; ".join(items), ""]
    open(args.out, "w").write("\n".join(text) + "\n")
    print("\n".join(text[6:20]))
    if not args.baseline:
        return 0
    if args.write_baseline:
        with open(args.baseline, "w") as out:
            out.writelines(sorted(key(r) + "\n" for r in rows if status(r) == "verified"))
        return 0
    good = {key(r) for r in rows if status(r) == "verified"}
    present = {key(r) for r in rows}
    lost = [k for k in open(args.baseline).read().split("\n") if k and k in present and k not in good]
    for k in lost[:40]:
        print("REGRESSION", k)
    return 1 if lost else 0


if __name__ == "__main__":
    sys.exit(main())
