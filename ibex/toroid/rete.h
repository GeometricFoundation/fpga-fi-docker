// A net made by yosys, computed for 64 runs at once, with faults in any place, and the memory of one path. Used by memoria.cpp and ibex-toro.cpp.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
typedef uint64_t W64;
struct Rete {
  struct G { int out, a, b, op; }; std::vector<G> gates; int nodes = 0, inputs = 0; std::vector<std::pair<int, int>> regs; std::vector<std::string> reg_name; std::map<std::string, std::vector<int>, std::less<>> port, twin;  // twin: the second wires of an input, driven together with the first
  explicit Rete(const std::string &file) {
    FILE *f = fopen(file.c_str(), "r"); int p, r, g; if (!f || fscanf(f, "%d %d %d %d", &nodes, &p, &r, &g) != 4) { fprintf(stderr, "no net %s\n", file.c_str()); exit(2); }
    inputs = p; int out = 2 + p + r; for (int i = 0; i < g; i++) { G x; if (fscanf(f, "%d %d %d", &x.op, &x.a, &x.b) != 3) exit(2); x.out = out++; gates.push_back(x); }
    char name[400]; for (int i = 0; i < r; i++) { int q, d; if (fscanf(f, "%d %d %399s", &q, &d, name) != 3) exit(2); regs.push_back({q, d}); reg_name.push_back(name); }
    int n; while (fscanf(f, "%399s %d", name, &n) == 2) { std::vector<int> v(n); for (int &i : v) if (fscanf(f, "%d", &i) != 1) exit(2); port[name] = v; } for (auto &x : port) { auto y = port.find(x.first + "_b"); if (y != port.end()) twin[x.first] = y->second; }
    fclose(f);
  }
  const std::vector<int> &at(const char *n) const { auto i = port.find(n); if (i == port.end()) { fprintf(stderr, "no port %s\n", n); exit(2); } return i->second; }
  std::vector<int> cone(const std::vector<const char *> &outs, const std::vector<const char *> &never) const {  // the gates that these outputs need
    std::vector<char> need(nodes, 0); for (auto o : outs) for (int i : at(o)) need[i] = 1; std::vector<int> r;
    for (size_t k = gates.size(); k--;) if (need[gates[k].out]) { need[gates[k].a] = need[gates[k].b] = 1; r.push_back(int(k)); }
    for (auto o : never) for (int i : at(o)) if (i > 1 && need[i]) { fprintf(stderr, "%s is needed too early\n", o); exit(2); }
    std::reverse(r.begin(), r.end()); return r;
  }
};
struct Guasto { int place, node, lane, how, cycle; bool live, done; int unit = 0; bool on = false; };  // how: 0 inverted for one cycle, 2 stuck at 0, 3 stuck at 1
struct Motore {
  const Rete *r = nullptr; std::vector<W64> v, nx; std::vector<Guasto> hits; std::vector<Rete::G> early; std::vector<int> early_at; const int *now = nullptr;  // now: time of each lane
  void set(const Rete &x, const std::vector<int> &cone) { r = &x; early_at = cone; early.clear(); for (int k : cone) early.push_back(x.gates[k]); }
  void start() { v.assign(r->nodes, 0); v[1] = ~(W64)0; nx.resize(r->regs.size()); hits.clear(); }
  int base() const { return 2 + r->inputs + int(r->regs.size()); }
  void fault(int node, int lane, int how, int cycle) { hits.push_back({node >= base() ? node - base() : -1, node, lane, how, cycle, false, false}); std::sort(hits.begin(), hits.end(), [](const Guasto &a, const Guasto &b) { return a.place < b.place; }); }
  void ready(W64 here = ~(W64)0) { for (auto &h : hits) { h.on = false; h.live = !h.done && now[h.lane] >= h.cycle && (here >> h.lane & 1); if (h.live && !h.how) h.done = true; } }  // once a cycle; here: lanes in which this circuit is the broken one
  void hit(const Guasto &h) { if (!h.live) return; const W64 b = (W64)1 << h.lane; if (!h.how) v[h.node] ^= b; else if (h.how == 3) v[h.node] |= b; else v[h.node] &= ~b; }
  void some(const std::vector<Rete::G> &g, int from, int to) { W64 *x = v.data(); static const W64 all = ~(W64)0, A[4] = {0, all, all, 0}, X[4] = {all, 0, all, all}, N[4] = {all, 0, 0, 0}; for (int k = from; k < to; k++) { const auto &e = g[k]; const W64 p = x[e.a], q = x[e.b]; x[e.out] = (p & q & A[e.op]) ^ ((p ^ q) & X[e.op]) ^ N[e.op]; } }
  // Inputs are put before every evaluation, so a fault on an input wire is applied each time; a flip-flop that is hit once must be hit once only.
  void roots(bool regs) { for (auto &h : hits) if (h.place < 0) { const bool reg = h.node >= 2 + r->inputs; if (!reg && !h.how && h.live) { if (!h.on) hit(h), h.on = true; else twice++; } else if (!reg || regs) hit(h); } }
  static inline std::atomic<long> twice{0};  // how often the old engine would have turned a wire back
  void unpin() { for (auto &h : hits) if (h.on) hit(h), h.on = false; }  // before some inputs are driven again in the same cycle
  void first() { roots(true); int from = 0; for (auto &h : hits) if (h.place >= 0) { auto p = std::lower_bound(early_at.begin(), early_at.end(), h.place); if (p == early_at.end() || *p != h.place) continue; const int to = int(p - early_at.begin()) + 1; some(early, from, to); from = to; hit(h); } some(early, from, int(early.size())); }
  void whole() { roots(false); int from = 0; for (auto &h : hits) if (h.place >= 0) { some(r->gates, from, h.place + 1); from = h.place + 1; hit(h); } some(r->gates, from, int(r->gates.size())); }
  void clock() { for (size_t i = 0; i < nx.size(); i++) nx[i] = v[r->regs[i].second]; for (size_t i = 0; i < nx.size(); i++) v[r->regs[i].first] = nx[i]; }
};
static inline void turn64(W64 a[64]) { W64 m = 0x00000000FFFFFFFFull; for (int j = 32; j; j >>= 1, m ^= m << j) for (int k = 0; k < 64; k = (k + j + 1) & ~j) { const W64 t = ((a[k] >> j) ^ a[k + j]) & m; a[k] ^= t << j; a[k + j] ^= t; } }  // rows and columns change places
static inline uint64_t codice(uint32_t d) { static const uint32_t m[7] = {0x2606BD25, 0xDEBA8050, 0x413D89AA, 0x31234ED1, 0xC2C1323B, 0x2DCC624C, 0x98505586}; uint64_t c = 0; for (int i = 0; i < 7; i++) c |= uint64_t(__builtin_parity(d & m[i])) << i; return c; }
static inline uint64_t piega(int a) { static const int col[15] = {3, 5, 9, 0x11, 0x21, 0x41, 6, 10, 0x12, 0x22, 0x42, 12, 0x14, 0x24, 0x44}; int f = 7; for (int i = 0; i < 15; i++) if (a >> i & 1) f ^= col[i]; return f; }
static inline uint64_t intera(uint32_t d, int place) { return d | (codice(d) ^ piega(place)) << 32; }  // a word as it lies in memory
static inline bool sana(uint64_t w, int place) { return codice(uint32_t(w)) == ((w >> 32 & 127) ^ piega(place)); }
enum { B_SPARE = 8, B_P = 9, B_Q = 11, B_LOG = 13, BANCHI = 15, RIGHE = 257 };
static inline int posto(int bank, int row, int ep) { return bank < 8 ? bank << 8 | row : bank < B_Q ? 1 << 13 | ep << 11 | row : 1 << 14 | 1 << 13 | ep << 11 | row; }

// The memory of one path in 64 runs: 13 banks and the log, with their faults. Kinds: 20 one bit turned; 21 a cell stuck; 22 a dead row; 23 a column stuck;
// 24 a dead bank; 25 a wire of the row address stuck; 26 nothing is written any more; 27 a square of 4 x 4 bits turned; 28 two banks filled with noise; 29 many words filled with noise.
struct Guasto2 { int kind = 0, cycle = 0, bank = 0, row = 0, bit = 0, value = 0; };
struct Memoria {
  enum { ENA, ROWA = ENA + 13, ROWP = ROWA + 72, ROWQ = ROWP + 9, ENB = ROWQ + 9, ROWB = ENB + 9, WE = ROWB + 8, WROW = WE + 9, WD = WROW + 8, WER = WD + 39, WROWP = WER + 4, WROWQ = WROWP + 9, WDP = WROWQ + 9, WDQ = WDP + 39, ENL = WDQ + 39, RL, WEL = RL + 8, WRL, WDL = WRL + 8, ROMROW = WDL + 57, PRWE = ROMROW + 11, PRWS, PRD, FILI = PRD + 64 };
  static std::vector<int> wires(const Rete &r) { std::vector<int> v; for (auto n : {"ena", "rowa", "rowp", "rowq", "enb", "rowb", "we", "wrow", "wd", "wer", "wrowp", "wrowq", "wdpf", "wdqf", "enl", "rl", "wel", "wrl", "wdl", "romrow", "prwe", "prws", "prd"}) { auto &x = r.at(n); v.insert(v.end(), x.begin(), x.end()); } if (v.size() != FILI) { fprintf(stderr, "wires %d not %d\n", int(v.size()), int(FILI)); exit(2); } return v; }
  std::vector<uint64_t> cell[64]; uint64_t outa[13][64], outb[9][64], outl[2][64], outrom[64]; W64 qa[13 * 39], qb[9 * 39], ql[114], qrom[39]; uint64_t pr[3][64]; Guasto2 f[64]; bool done[64], hot[64]; const std::vector<uint32_t> *image = nullptr;
  uint64_t &at(int l, int bank, int row) { return cell[l][bank * RIGHE + row]; }
  static uint64_t noise(uint64_t x) { x ^= x >> 31; x *= 0x9E3779B97F4A7C15ull; x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; return x ^ x >> 32; }
  static uint64_t by(uint64_t w, int k) { while (k--) w = (w << 1 & ((1ull << 39) - 1)) ^ (w >> 38 & 1 ? 0x11 : 0); return w; }
  uint64_t sum(int l) { uint64_t s = 0; for (int i = 0; i < 256; i++) { uint64_t r = 0; for (int b = 7; b >= 0; b--) r = by(r, 3) ^ r ^ at(l, b, i) ^ piega(b << 8 | i) << 32; s = by(s, 1) ^ r; } return s; }  // every word with its weight, computed in the plainest way
  void rings(int l, int ep) {  // P and Q from the data, computed in the plainest way
    for (int i = 0; i < 256; i++) { uint32_t x = 0; for (int b = 0; b < 8; b++) x ^= uint32_t(at(l, b, i)); at(l, B_P + (ep & 1), i) = intera(x, posto(B_P, i, ep)); }
    for (int d = 0; d < 257; d++) { uint32_t x = 0; for (int b = 0; b < 8; b++) { const int i = (d - b + 257) % 257; if (i < 256) x ^= uint32_t(at(l, b, i)); } at(l, B_Q + (ep & 1), d) = intera(x, posto(B_Q, d, ep)); } }
  void start(const std::vector<uint32_t> &im) { image = &im; memset(outa, 0, sizeof outa); memset(outb, 0, sizeof outb); memset(outl, 0, sizeof outl); memset(outrom, 0, sizeof outrom); memset(qa, 0, sizeof qa); memset(qb, 0, sizeof qb); memset(ql, 0, sizeof ql); memset(qrom, 0, sizeof qrom);
    for (int l = 0; l < 64; l++) { cell[l].assign(BANCHI * RIGHE, 0); for (int i = 0; i < 2048; i++) at(l, i >> 8, i & 255) = intera(im[i], i); rings(l, 0); for (auto &p : pr) p[l] = sum(l) << 20; done[l] = hot[l] = false; f[l] = Guasto2(); } }
  uint64_t voted(int l) const { return (pr[0][l] & pr[1][l]) | (pr[2][l] & (pr[0][l] | pr[1][l])); }
  int row(int l, int bank, int r) const { const Guasto2 &q = f[l]; return hot[l] && q.kind == 25 && q.bank == bank ? (q.value ? r | 1 << q.bit : r & ~(1 << q.bit)) : r; }
  uint64_t read(int l, int bank, int r) { r = row(l, bank, r); if (r >= RIGHE) return 0; uint64_t w = at(l, bank, r); const Guasto2 &q = f[l]; if (!hot[l] || q.bank != bank) return w;
    const uint64_t b = 1ull << q.bit; if ((q.kind == 21 && r == q.row) || q.kind == 23) w = q.value ? w | b : w & ~b; if ((q.kind == 22 && r == q.row) || q.kind == 24) w = q.value ? ~0ull : 0; return w; }
  void write(int l, int bank, int r, uint64_t w) { r = row(l, bank, r); const Guasto2 &q = f[l]; if (r >= RIGHE || (hot[l] && q.kind == 26 && q.bank == bank)) return; at(l, bank, r) = w; }
  void time(int l, int now) { Guasto2 &q = f[l]; if (!q.kind || done[l] || now < q.cycle) return; done[l] = true;
    if (q.kind == 20) at(l, q.bank, q.row) ^= 1ull << q.bit;
    if (q.kind == 27) for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) at(l, q.bank, (q.row + i) % 256) ^= 1ull << (q.bit + j) % 39;
    if (q.kind == 28) for (int b : {q.bank, q.row}) for (int i = 0; i < RIGHE; i++) at(l, b, i) = noise(i + 1000 * b + 77777ull * q.bit) & ((1ull << 39) - 1);
    if (q.kind == 29) for (int k = 0; k < q.row; k++) { const uint64_t x = noise(k + 999ull * q.bit); at(l, int(x % 13), int((x >> 20) % 256)) = noise(x) & ((1ull << 39) - 1); }
    if (q.kind >= 21 && q.kind <= 26) hot[l] = true; }
  static void back(const uint64_t *w, W64 *planes, int n) { W64 t[64]; memcpy(t, w, sizeof t); turn64(t); memcpy(planes, t, n * sizeof(W64)); }
  static int bits(W64 x, int at, int n) { return int(x >> at & ((1u << n) - 1)); }
  // One cycle: writes first, then reads. wire(k) is wire number k of the guardian of each run, already chosen.
  template <class F> void cycle(F wire) {
    auto group = [&](W64 *g, std::initializer_list<std::pair<int, int>> list) { memset(g, 0, 64 * sizeof(W64)); int k = 0; for (auto &x : list) for (int i = 0; i < x.second; i++) g[k++] = wire(x.first + i); };
    W64 c[64], r1[64], r2[64], r3[64], any[39], d[64], e[64];
    group(c, {{ENA, 13}, {ENB, 9}, {WE, 9}, {WER, 4}, {ENL, 1}, {WEL, 1}, {PRWE, 1}, {PRWS, 1}}); memcpy(any, c, sizeof any); turn64(c);
    group(r1, {{ROWA, 9}, {ROWB, 8}, {WROW, 8}, {RL, 8}, {WRL, 8}, {ROWP, 9}, {WROWP, 9}}); turn64(r1); group(r2, {{ROWA + 9, 63}}); turn64(r2); group(r3, {{ROWQ, 9}, {WROWQ, 9}, {ROMROW, 11}}); turn64(r3);
    W64 some = 0; for (int b = 0; b < 9; b++) some |= any[22 + b]; if (some) { group(e, {{WD, 39}}); turn64(e); }
    for (int b = 0; b < 9; b++) if (any[22 + b]) { for (W64 w = any[22 + b]; w; w &= w - 1) { const int l = __builtin_ctzll(w); write(l, b, bits(r1[l], 17, 8), e[l]); } }
    for (int b = 0; b < 4; b++) if (any[31 + b]) { group(d, {{b < 2 ? WDP : WDQ, 39}}); turn64(d); for (W64 w = any[31 + b]; w; w &= w - 1) { const int l = __builtin_ctzll(w); write(l, B_P + b, b < 2 ? bits(r1[l], 50, 9) : bits(r3[l], 9, 9), d[l]); } }
    if (any[36]) { group(d, {{WDL, 57}}); turn64(d); for (W64 w = any[36]; w; w &= w - 1) { const int l = __builtin_ctzll(w); for (int k : {0, 1}) write(l, B_LOG + k, bits(r1[l], 33, 8), d[l]); } }
    for (int b = 0; b < 13; b++) if (any[b]) { for (W64 w = any[b]; w; w &= w - 1) { const int l = __builtin_ctzll(w); const int k = b == 8 ? int(voted(l) >> 7 & 7) : b;  // the spare hears the address of the bank that it replaces
        const int r = b < 9 ? (k ? bits(r2[l], 9 * (k - 1), 9) : bits(r1[l], 0, 9)) : b < 11 ? bits(r1[l], 41, 9) : bits(r3[l], 0, 9); outa[b][l] = read(l, b, r); } back(outa[b], qa + 39 * b, 39); }
    for (int b = 0; b < 9; b++) if (any[13 + b]) { for (W64 w = any[13 + b]; w; w &= w - 1) { const int l = __builtin_ctzll(w); outb[b][l] = read(l, b, bits(r1[l], 9, 8)); } back(outb[b], qb + 39 * b, 39); }
    if (any[35]) { for (W64 w = any[35]; w; w &= w - 1) { const int l = __builtin_ctzll(w); for (int k : {0, 1}) outl[k][l] = read(l, B_LOG + k, bits(r1[l], 25, 8)); } for (int k : {0, 1}) back(outl[k], ql + 57 * k, 57); }
    for (int l = 0; l < 64; l++) { const int i = bits(r3[l], 18, 11); outrom[l] = intera((*image)[i], i); } back(outrom, qrom, 39);
    if (any[37] | any[38]) { const uint64_t low = ((1ull << 20) - 1) | 31ull << 59; group(d, {{PRD, 64}}); turn64(d); for (W64 w = any[37]; w; w &= w - 1) { const int l = __builtin_ctzll(w); for (auto &p : pr) p[l] = (p[l] & ~low) | (d[l] & low); } for (W64 w = any[38]; w; w &= w - 1) { const int l = __builtin_ctzll(w); for (auto &p : pr) p[l] = (p[l] & low) | (d[l] & ~low); } }
  }
};

