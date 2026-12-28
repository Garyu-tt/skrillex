/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Bounded enumeration of AArch64 replacements for one window.  This is only a
 * filter: a candidate that agrees with the window on every test vector goes to
 * the SMT proof in superopt.py, which has its own statement of the semantics.
 *
 * stdin:  maxlen ncode nlive ncond nextra
 *         nlive register numbers (32 = NZCV)
 *         nextra lines: twelve registers and NZCV, counterexamples from the prover
 *         ncode lines: op sf rd rn rm shift amount imm cond  (rn/rm -1 = none)
 * stdout: one candidate per line, instructions separated by ';'. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MOV, MOVK, ADD, SUB, ADDS, SUBS, AND, ORR, EOR, BIC, ANDS, UBFM, SBFM, BFM, CSEL, CSINC };
enum { ZR = 31, FLAGS = 32, VECTORS = 48, MAXREG = 12, MAXCODE = 8, MAXLEN = 4, MAXT = 200000 };

typedef struct { int op, sf, rd, rn, rm, shift, amount, cond; uint64_t imm; } Ins;
typedef struct { uint64_t r[MAXREG]; unsigned nzcv; } State;

static Ins code[MAXCODE], *templates, chosen[MAXLEN];
static int ncode, nlive, live[MAXREG + 1], ntemplates, maxlen, found, orig_path;
static State input[VECTORS], want[VECTORS], state[MAXLEN + 1][VECTORS];

static uint64_t mask(int sf) { return sf == 64 ? ~UINT64_C(0) : 0xffffffffu; }

static void step(const Ins *i, State *s) {
    const uint64_t m = mask(i->sf);
    const int top = i->sf - 1;
#define GET(x) ((x) == ZR ? 0 : s->r[x] & m)
    uint64_t y = i->imm & m, x, v = 0;
    if (i->rm >= 0) {
        y = GET(i->rm);
        if (i->amount) {
            const unsigned n = (unsigned)i->amount;
            if (i->shift == 0) y = y << n & m;
            else if (i->shift == 1) y >>= n;
            else if (i->shift == 2) y = (uint64_t)((int64_t)(y << (63 - top)) >> (63 - top) >> n) & m;
            else y = (y >> n | y << (i->sf - (int)n)) & m;
        }
    }
    x = i->rn >= 0 ? GET(i->rn) : 0;
    switch (i->op) {
    case MOV: v = y; break;
    case MOVK: v = (x & ~(UINT64_C(0xffff) << i->amount)) | i->imm << i->amount; break;
    case ADD: v = x + y; break;
    case SUB: v = x - y; break;
    case ADDS:
    case SUBS: {
        const uint64_t b = i->op == SUBS ? ~y & m : y;
        const unsigned carry = i->op == SUBS;
        v = (x + b + carry) & m;
        const unsigned n = (unsigned)(v >> top) & 1u, z = v == 0;
        const unsigned c = carry ? (v <= x) : (v < x);
        const unsigned o = (unsigned)((~(x ^ b) & (x ^ v)) >> top) & 1u;
        s->nzcv = n << 3 | z << 2 | c << 1 | o;
        break;
    }
    case AND: v = x & y; break;
    case ORR: v = x | y; break;
    case EOR: v = x ^ y; break;
    case BIC: v = x & ~y; break;
    case ANDS:
        v = x & y;
        s->nzcv = ((unsigned)(v >> top) & 1u) << 3 | (unsigned)((v & m) == 0) << 2;
        break;
    case UBFM:
    case SBFM:
    case BFM: {
        const int r = i->amount, sbits = (int)i->imm;
        const int width = sbits >= r ? sbits - r + 1 : sbits + 1;
        const int lsb = sbits >= r ? 0 : i->sf - r;
        const uint64_t ones = width >= 64 ? ~UINT64_C(0) : (UINT64_C(1) << width) - 1;
        const uint64_t field = (sbits >= r ? x >> r : x) & ones;
        if (i->op == BFM) v = (GET(i->rd) & ~(ones << lsb)) | field << lsb;
        else {
            v = field << lsb;
            if (i->op == SBFM && (field >> (width - 1) & 1u) && lsb + width < 64)
                v |= ~UINT64_C(0) << (lsb + width);
        }
        break;
    }
    default: { /* CSEL, CSINC */
        const unsigned n = s->nzcv >> 3 & 1u, z = s->nzcv >> 2 & 1u, c = s->nzcv >> 1 & 1u,
                       o = s->nzcv & 1u;
        const unsigned base[7] = {z, c, n, o, c && !z, n == o, n == o && !z};
        const unsigned holds = base[i->cond >> 1] ^ (unsigned)(i->cond & 1);
        v = holds ? x : (i->rm >= 0 ? GET(i->rm) : 0) + (i->op == CSINC);
        break;
    }
    }
    if (i->rd != ZR) s->r[i->rd] = v & m;
#undef GET
}

static int sets_flags(int op) { return op == ADDS || op == SUBS || op == ANDS; }

/* Cortex-A57 optimisation guide: shifted operands and bitfield insert take two
 * cycles on the multi-cycle pipe, everything else here one on either ALU. */
static int latency(const Ins *i) {
    if (i->op == BFM || (i->rm >= 0 && i->amount && i->op >= ADD && i->op <= ANDS)) return 2;
    return 1;
}

/* Longest dependency chain ending in something live. */
static int critical_path(const Ins *seq, int n) {
    int ready[FLAGS + 1] = {0};
    for (int k = 0; k < n; ++k) {
        const Ins *i = &seq[k];
        int at = 0;
        if (i->rn >= 0 && i->rn != ZR && ready[i->rn] > at) at = ready[i->rn];
        if (i->rm >= 0 && i->rm != ZR && ready[i->rm] > at) at = ready[i->rm];
        if (i->op == BFM && ready[i->rd] > at) at = ready[i->rd];
        if ((i->op == CSEL || i->op == CSINC) && ready[FLAGS] > at) at = ready[FLAGS];
        at += latency(i);
        if (i->rd != ZR) ready[i->rd] = at;
        if (sets_flags(i->op)) ready[FLAGS] = at;
    }
    int longest = 0;
    for (int k = 0; k < nlive; ++k)
        if (ready[live[k]] > longest) longest = ready[live[k]];
    return longest;
}

static int agrees(const State *got) {
    for (int v = 0; v < VECTORS; ++v)
        for (int k = 0; k < nlive; ++k) {
            if (live[k] == FLAGS) {
                if (got[v].nzcv != want[v].nzcv) return 0;
            } else if (got[v].r[live[k]] != want[v].r[live[k]]) return 0;
        }
    return 1;
}

static void emit(int n) {
    for (int k = 0; k < n; ++k) {
        const Ins *i = &chosen[k];
        printf("%d %d %d %d %d %d %d %llu %d%s", i->op, i->sf, i->rd, i->rn, i->rm, i->shift,
               i->amount, (unsigned long long)i->imm, i->cond, k + 1 < n ? ";" : "\n");
    }
    ++found;
}

static void search(int depth, int len, unsigned written, unsigned inputs) {
    const int last = depth == len - 1;
    for (int t = 0; t < ntemplates && found < 24; ++t) {
        const Ins *i = &templates[t];
        const unsigned readable = written | inputs;
        if (i->rn >= 0 && i->rn != ZR && !(readable >> i->rn & 1u)) continue;
        if (i->rm >= 0 && i->rm != ZR && !(readable >> i->rm & 1u)) continue;
        if (i->op == BFM && !(readable >> i->rd & 1u)) continue;
        if (last) {
            int useful = 0;
            for (int k = 0; k < nlive; ++k)
                useful |= live[k] == i->rd || (live[k] == FLAGS && sets_flags(i->op));
            if (!useful) continue;
        }
        chosen[depth] = *i;
        /* Early exit on the first vectors for the common case of a mismatch. */
        int v = 0;
        for (; v < VECTORS; ++v) {
            state[depth + 1][v] = state[depth][v];
            step(i, &state[depth + 1][v]);
            if (last)
                for (int k = 0; k < nlive; ++k) {
                    const int r = live[k];
                    if (r == FLAGS ? state[depth + 1][v].nzcv != want[v].nzcv
                                   : state[depth + 1][v].r[r] != want[v].r[r]) goto next;
                }
        }
        if (last) {
            if (len < ncode ? critical_path(chosen, len) <= orig_path
                            : critical_path(chosen, len) < orig_path)
                emit(len);
        } else {
            search(depth + 1, len, written | (i->rd == ZR ? 0 : 1u << i->rd), inputs);
        }
    next:;
    }
}

/* What one instruction can encode. */
static int logical_imm(uint64_t v, int sf) {
    if (sf == 32) v = (v & 0xffffffffu) | v << 32;
    if (v == 0 || v == ~UINT64_C(0)) return 0;
    for (int size = 2; size <= 64; size *= 2) {
        const uint64_t m = size == 64 ? ~UINT64_C(0) : (UINT64_C(1) << size) - 1, e = v & m;
        int repeats = 1;
        for (int at = size; at < 64; at += size) repeats &= (v >> at & m) == e;
        if (!repeats) continue;
        int turns = 0;
        for (int b = 0; b < size; ++b) turns += (e >> b & 1u) != (e >> ((b + 1) % size) & 1u);
        return turns == 2;
    }
    return 0;
}

static int arithmetic_imm(uint64_t v) { return v < 4096 || (!(v & 0xfff) && v < (4096u << 12)); }

static int move_imm(uint64_t v, int sf) {
    int zero = 0, ones = 0;
    for (int at = 0; at < sf; at += 16) {
        zero += (v >> at & 0xffff) != 0;
        ones += (v >> at & 0xffff) != 0xffff;
    }
    return zero <= 1 || ones <= 1 || logical_imm(v, sf);
}

static void add_template(Ins i) {
    if (ntemplates < MAXT) templates[ntemplates++] = i;
}

static int read_ins(Ins *i) {
    unsigned long long imm;
    if (scanf("%d %d %d %d %d %d %d %llu %d", &i->op, &i->sf, &i->rd, &i->rn, &i->rm, &i->shift,
              &i->amount, &imm, &i->cond) != 9) return 0;
    i->imm = imm;
    return 1;
}

/* For selftest.py: each line is one instruction, twelve registers and NZCV; the
 * answer is the twelve registers and NZCV afterwards. */
static int evaluate_lines(void) {
    Ins i;
    while (read_ins(&i)) {
        State s;
        unsigned long long x;
        for (int r = 0; r < MAXREG; ++r) {
            if (scanf("%llu", &x) != 1) return 2;
            s.r[r] = x;
        }
        if (scanf("%u", &s.nzcv) != 1) return 2;
        step(&i, &s);
        for (int r = 0; r < MAXREG; ++r) printf("%llu ", (unsigned long long)s.r[r]);
        printf("%u\n", s.nzcv);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--eval")) return evaluate_lines();
    int ncond, nextra;
    if (scanf("%d %d %d %d %d", &maxlen, &ncode, &nlive, &ncond, &nextra) != 5 ||
        ncode > MAXCODE || maxlen > MAXLEN || nlive > MAXREG || nextra > VECTORS) return 2;
    for (int k = 0; k < nlive; ++k)
        if (scanf("%d", &live[k]) != 1) return 2;
    static State extra[VECTORS];
    for (int v = 0; v < nextra; ++v) {
        unsigned long long x;
        for (int r = 0; r < MAXREG; ++r) {
            if (scanf("%llu", &x) != 1) return 2;
            extra[v].r[r] = x;
        }
        if (scanf("%u", &extra[v].nzcv) != 1) return 2;
    }
    unsigned written = 0, inputs = 0, nregs = 0;
    uint64_t consts[64];
    int amounts[16], nconsts = 0, namounts = 0;
    for (int k = 0; k < ncode; ++k) {
        Ins *i = &code[k];
        if (!read_ins(i)) return 2;
        const int used[3] = {i->rn, i->rm, i->op == BFM ? i->rd : -1};
        for (int u = 0; u < 3; ++u)
            if (used[u] >= 0 && used[u] != ZR) {
                if (!(written >> used[u] & 1u)) inputs |= 1u << used[u];
                if ((unsigned)used[u] >= nregs) nregs = (unsigned)used[u] + 1;
            }
        if (i->rd != ZR) {
            written |= 1u << i->rd;
            if ((unsigned)i->rd >= nregs) nregs = (unsigned)i->rd + 1;
        }
    }
    if (nregs > MAXREG) return 2;

    /* Immediates: those of the window, their pairwise combinations, and 0, 1. */
    consts[nconsts++] = 0;
    consts[nconsts++] = 1;
    for (int k = 0; k < ncode; ++k)
        if (code[k].rm < 0 && code[k].op < UBFM) {
            const uint64_t c = code[k].op == MOVK ? code[k].imm << code[k].amount : code[k].imm;
            if (nconsts < 16) consts[nconsts++] = c;
        }
    const int base = nconsts;
    for (int a = 2; a < base; ++a)
        for (int b = 2; b < base && nconsts < 60; ++b) {
            const uint64_t made[3] = {consts[a] + consts[b], consts[a] - consts[b],
                                      consts[a] | consts[b]};
            for (int m = 0; m < 3 && nconsts < 60; ++m) {
                int seen = 0;
                for (int c = 0; c < nconsts; ++c) seen |= consts[c] == made[m];
                if (!seen) consts[nconsts++] = made[m];
            }
        }
    amounts[namounts++] = 0;
    for (int k = 0; k < ncode; ++k)
        if (code[k].rm >= 0 && code[k].amount && namounts < 8) amounts[namounts++] = code[k].amount;

    templates = malloc(sizeof *templates * MAXT);
    if (!templates) return 2;
    int flags_read = 0, flags_matter = 0;
    for (int k = 0; k < ncode; ++k) flags_read |= code[k].op == CSEL || code[k].op == CSINC;
    for (int k = 0; k < nlive; ++k) flags_matter |= live[k] == FLAGS;
    for (int sf = 32; sf <= 64; sf += 32)
        for (int rd = 0; rd <= ZR; ++rd) {
            if (rd != ZR && !(written >> rd & 1u)) continue;
            int sources[MAXREG + 1], ns = 0;
            for (int r = 0; r < (int)nregs; ++r) sources[ns++] = r;
            sources[ns++] = ZR;
            if (rd != ZR) {
                for (int c = 0; c < nconsts; ++c)
                    if (move_imm(consts[c] & mask(sf), sf))
                        add_template((Ins){MOV, sf, rd, -1, -1, 0, 0, 0, consts[c] & mask(sf)});
                for (int a = 0; a < ns; ++a)
                    add_template((Ins){MOV, sf, rd, -1, sources[a], 0, 0, 0, 0});
                for (int k = 0; k < ncode; ++k)
                    if (code[k].op == MOVK)
                        add_template((Ins){MOVK, sf, rd, rd, -1, 0, code[k].amount, 0, code[k].imm});
            }
            for (int op = ADD; op <= ANDS; ++op) {
                if (rd == ZR && !sets_flags(op)) continue;
                if (sets_flags(op) && !flags_matter && !flags_read) continue;
                for (int a = 0; a < ns; ++a) {
                    const int rn = sources[a];
                    for (int b = 0; b < ns; ++b)
                        for (int s = 0; s < namounts; ++s) {
                            if (amounts[s] >= sf) continue;
                            add_template((Ins){op, sf, rd, rn, sources[b], 0, amounts[s], 0, 0});
                            if (amounts[s])
                                add_template((Ins){op, sf, rd, rn, sources[b], 1, amounts[s], 0, 0});
                        }
                    for (int c = 0; c < nconsts; ++c) {
                        const uint64_t v = consts[c] & mask(sf);
                        if (op <= SUBS ? arithmetic_imm(v) : op != BIC && logical_imm(v, sf))
                            add_template((Ins){op, sf, rd, rn, -1, 0, 0, 0, v});
                    }
                }
            }
            if (rd == ZR) continue;
            for (int k = 0; k < ncode; ++k)
                if (code[k].op >= UBFM && code[k].op <= BFM)
                    for (int a = 0; a < ns; ++a)
                        if (code[k].sf == sf)
                            add_template((Ins){code[k].op, sf, rd, sources[a], -1, 0,
                                               code[k].amount, 0, code[k].imm});
            /* Zero extensions, which the window may spell some other way. */
            static const int widths[] = {8, 16, 32};
            for (int w = 0; w < 3; ++w)
                for (int a = 0; a < ns; ++a)
                    add_template((Ins){UBFM, sf, rd, sources[a], -1, 0, 0, 0,
                                       (uint64_t)widths[w] - 1});
            if (flags_read)
                for (int c = 0; c < ncond; ++c)
                    for (int a = 0; a < ns; ++a)
                        for (int b = 0; b < ns; ++b)
                            for (int op = CSEL; op <= CSINC; ++op)
                                add_template((Ins){op, sf, rd, sources[a], sources[b], 0, 0, c, 0});
        }

    /* Test vectors: edges, the window's constants and their neighbours, noise. */
    uint64_t seed = UINT64_C(0x9e3779b97f4a7c15);
    for (int v = 0; v < VECTORS; ++v) {
        for (int r = 0; r < MAXREG; ++r) {
            seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
            uint64_t x = seed;
            static const uint64_t edges[] = {0, 1, ~UINT64_C(0), UINT64_C(1) << 63,
                                             UINT64_C(1) << 31, 0xffffffffu, 0x7fffffffu, 2};
            const unsigned kind = (unsigned)(seed >> 60);
            if (kind < 5) x = edges[(seed >> 40) % 8];
            else if (kind < 9) x = consts[(seed >> 40) % (unsigned)nconsts] + (seed >> 20 & 3) - 1;
            input[v].r[r] = x;
        }
        input[v].nzcv = (unsigned)(seed >> 8) & 15u;
        if (v < nextra) input[v] = extra[v]; /* first, so a mismatch exits early */
        want[v] = input[v];
        for (int k = 0; k < ncode; ++k) step(&code[k], &want[v]);
        state[0][v] = input[v];
    }
    orig_path = critical_path(code, ncode);
    fprintf(stderr, "templates=%d path=%d\n", ntemplates, orig_path);
    if (!nlive) return 0;
    if (agrees(state[0])) {
        printf("-\n"); /* the whole window does nothing that is live */
        return 0;
    }
    for (int len = 1; len <= maxlen && len <= ncode && !found; ++len) search(0, len, 0, inputs);
    return 0;
}
