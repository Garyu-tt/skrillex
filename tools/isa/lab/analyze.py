import collections, csv, sys
rows = list(csv.DictReader(open(sys.argv[1]), delimiter="\t"))
def key(r): return (r["map"], r["opcode"], r["prefix"], r["w"], r["mnemonic"], r["operands"])
base = {key(r): r for r in rows if r["variant"] == "base"}
def v(r): return r["verdict"].split(":")[0].split("+")[0]
real = [r for r in rows if r["cpu"] != "ud"]
print("real rows", len(real), "of", len(rows))
b = [r for r in real if r["variant"] == "base"]
print("base forms", len(b), collections.Counter(v(r) for r in b))
print("-- variant coverage where base form is accepted")
tot, bad = collections.Counter(), collections.Counter()
ex = collections.defaultdict(list)
for r in real:
    if r["variant"] == "base" or key(r) not in base: continue
    if v(base[key(r)]) == "missing": continue
    tot[r["variant"]] += 1
    if v(r) == "missing":
        bad[r["variant"]] += 1
        if len(ex[r["variant"]]) < 6: ex[r["variant"]].append(r["mnemonic"] + " " + r["operands"] + " " + r["bytes"])
for k in tot: print(k, "missing", bad[k], "of", tot[k], ex[k])
m = collections.Counter(r["mnemonic"] for r in b if v(r) == "missing")
print("-- missing base mnemonics", len(m), sum(m.values()))
print(" ".join(f"{k}:{n}" for k, n in sorted(m.items(), key=lambda kv: (-kv[1], kv[0]))))
