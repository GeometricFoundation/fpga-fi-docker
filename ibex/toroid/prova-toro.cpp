// Dimostrazione del ciclo completo sul progetto 8 (solo sul modello simulato). Compilare nella cartella di arbitro.cpp:
//   g++ -O2 -march=native -std=c++17 prova.cpp -o prova.exe -lz3      Uso: prova.exe contenimento
// Le porte vengono valutate con simboli al posto dei valori: ogni risultato vale quindi per tutti gli stati e tutti gli ingressi.
#if PROGRAM
#if PROGRAM == 1
#define A_STAGES 5
#define A_OUT 4
#define A_HELD 20
#define A_IDX 5
#define NAME "crc"
#elif PROGRAM == 2
#define A_STAGES 7
#define A_OUT 36
#define A_HELD 108
#define A_IDX 7
#define NAME "matrix"
#else
#define A_STAGES 3
#define A_OUT 24
#define A_HELD 48
#define A_IDX 6
#define NAME "sort"
#endif
#define BANKS 8
#define A_WALK 272
#define A_ROUND 9
// The watchdog counts the longest stage done by one processor alone, a restore and a margin of a quarter and 100.
#if PROGRAM == 3
#define A_SINCE 14
#define A_LIMIT 13000
#else
#define A_SINCE 13
#define A_LIMIT 7000
#endif
#endif
#define main arbitro_main
#include "arbitro-toro.cpp"
#undef main
#include <mutex>
#include <set>
#include <unordered_map>
#include <z3++.h>

// ---- formulas: literal = 2 * node + 1 if negated; node 0 is false. AND of two, XOR of a set. ----------------------
struct Sym {
  struct Node { int kind, a, b; V set; };
  std::vector<Node> node; std::unordered_map<uint64_t, int> ands; std::map<V, int> xors; std::unordered_map<int, int> assume;
  Sym() { node.push_back({0, 0, 0, {}}); }
  int var() { node.push_back({1, 0, 0, {}}); return 2 * (node.size() - 1); }
  int known(int id) { auto p = assume.find(id); return p == assume.end() ? 2 * id : p->second; }
  int both(int x, int y) {
    if (x > y) std::swap(x, y);
    if (x == 0 || (x ^ y) == 1) return 0;
    if (x == 1 || x == y) return y;
    for (int t = 0; t < 2; t++, std::swap(x, y)) {
      if (node[y >> 1].kind != 2) continue;
      const int p = node[y >> 1].a, q = node[y >> 1].b;
      if (!(y & 1)) { if (p == x || q == x) return y; if ((p ^ x) == 1 || (q ^ x) == 1) return 0; }
      else { if ((p ^ x) == 1 || (q ^ x) == 1) return x; if (p == x) return both(x, q ^ 1); if (q == x) return both(x, p ^ 1); }
    }
    if (x > y) std::swap(x, y);
    const uint64_t key = (uint64_t)x << 32 | (uint32_t)y; auto p = ands.find(key); if (p != ands.end()) return known(p->second);
    node.push_back({2, x, y, {}}); ands[key] = node.size() - 1; return known(node.size() - 1);
  }
  int either(int x, int y) { return both(x ^ 1, y ^ 1) ^ 1; }
  int odd(int x, int y) {
    const int sign = (x ^ y) & 1, p = x >> 1, q = y >> 1; if (!p) return (2 * q) ^ sign; if (!q) return (2 * p) ^ sign;
    const V one = node[p].kind == 3 ? node[p].set : V{p}, two = node[q].kind == 3 ? node[q].set : V{q}; V r;
    std::set_symmetric_difference(one.begin(), one.end(), two.begin(), two.end(), std::back_inserter(r));
    if (r.empty()) return sign;
    if (r.size() == 1) return (2 * r[0]) ^ sign;
    auto k = xors.find(r); if (k != xors.end()) return known(k->second) ^ sign;
    node.push_back({3, 0, 0, r}); xors[r] = node.size() - 1; return known(node.size() - 1) ^ sign;
  }
  int tree(bool is_xor, V v, int none) {
    if (v.empty()) return none;
    while (v.size() > 1) { V n; for (size_t i = 0; i < v.size(); i += 2) n.push_back(i + 1 < v.size() ? is_xor ? odd(v[i], v[i + 1]) : both(v[i], v[i + 1]) : v[i]); v = n; }
    return v[0];
  }
  int gate(int op, int x, int y) { return op == NOT ? x ^ 1 : op == AND ? both(x, y) : op == OR ? either(x, y) : odd(x, y); }
};
static const int BITS = first_values().size();
enum { IDLE, GAPS, NOBODY, TEST0 };
static const char *MODE[] = {"no self-test", "between two copies", "copy number 3 (never used)", "copy 0 under test", "copy 1 under test", "copy 2 under test"};

struct Proof {
  const Arbiter &m; const Net &n; Sym s; V v, S, K, in, watch; int start = 0, tested = -1, gap = 0; bool quiet_rom = false;
  explicit Proof(const Arbiter &m) : m(m), n(m.n), v(m.n.op.size(), -1) { v[0] = 0; v[1] = 1; }
  V vars(int k) { V r; while (k--) r.push_back(s.var()); return r; }
  std::vector<V> columns(const V &x) { std::vector<V> col(64); for (size_t i = 0; i < x.size(); i++) col[i < BITS ? column(i, 8) : i - BITS].push_back(x[i]); return col; }
  V sealed(const V &x) { V r = x; auto col = columns(x); for (int i = 0; i < 64; i++) r.push_back(s.tree(true, col[i], 0) ^ (i == 0)); return r; }
  int fits(const V &x) { auto col = columns(x); V f; for (int i = 0; i < 64; i++) f.push_back(s.tree(true, col[i], 0) ^ (i != 0)); return s.tree(false, f, 1); }
  void put(const V &where, const V &what) { for (size_t i = 0; i < where.size(); i++) v[where[i]] = what[i]; }
  // Everything that the sound copies share: agreed state S, control K, inputs of the work.
  void common(int mode, bool idle) {
    S = vars(BITS); K = vars(39); in = vars(MISSION); start = s.var();
    K[0] = mode != IDLE; if (mode != IDLE) K[33] = K[34] = K[35] = 0; if (mode != IDLE) K[16] = mode == GAPS;
    if (mode >= NOBODY) { const int copy = mode == NOBODY ? 3 : mode - TEST0; K[1] = copy & 1; K[2] = copy >> 1; }
    if (mode == IDLE) K[1] = K[2] = 0; if (mode == GAPS) { K[1] = gap & 1; K[2] = gap >> 1; }  // kept true: see containment
    if (idle) in[0] = in[1] = 0;
    if (mode != IDLE) start = 0;  // the world asks only when no test is running
    if (mode >= TEST0) { tested = mode - TEST0; watch = vars(78); watch[74] = watch[75] = watch[76] = 1; watch[74 + tested] = 0; }
  }
  void inputs(int c) {
    put(m.pins[c].all(), in); v[m.tp[c].begin[0]] = start; for (int i : m.tp[c].word()) if (n.op[i] == PIN) v[i] = s.var();  // the pattern memory may say anything
    // ... except what check_memories finds true of the real ones: the watchers expect the same answers, and every word has an odd number of ones.
    const TestPins &p2 = m.tp[c]; if (watch.empty()) { watch = vars(64 + 1 + 6 + 2 + 5); }
    V at = p2.expect; for (const V *q : {&p2.fit, &p2.orders, &p2.check, &p2.flags}) at.insert(at.end(), q->begin(), q->end());
    if (tested != c) put(at, watch); else put(p2.flags, V(watch.end() - 5, watch.end()));
    if (quiet_rom && tested != c) { std::set<int> kept(at.begin(), at.end()); for (int i : p2.word()) if (n.op[i] == PIN && !kept.count(i)) v[i] = 0; if (tested < 0) for (int i : at) v[i] = 0; }  // a watcher gets the expected answers and nothing else; no test, no word
    int sum = 1; for (int i : p2.word()) if (n.op[i] == PIN && i != p2.sum[0]) sum = s.odd(sum, v[i]);
    v[p2.sum[0]] = sum;
  }
  // The control that sound copies x and y share: x and y have accused nobody wrongly so far, and are not accused by each other.
  static int slot(int z, int o) { return 18 + 2 * z + (o > z ? o - 1 : o); }
  void sane(int x, int y, bool both_sound) {
    const int c = 3 - x - y; K[slot(x, y)] = 0; if (both_sound) { K[slot(y, x)] = 0; K[slot(c, x)] = K[slot(c, y)]; }
    for (int z : {x, y}) { if (z == y && !both_sound) continue; K[24 + z] = K[27 + z] = K[33 + z] = 0; }
  }
  long accused(const V &k, int x) const { return (k[24 + x] != 0) + (k[27 + x] != 0) + (k[33 + x] != 0); }
  void unit(int c, int u) { for (int l = 0; l < 3; l++) { v[m.lane[c][2 * l]] = u & 1; v[m.lane[c][2 * l + 1]] = u >> 1; } }
  void sound(int c, int u) { put(m.regs[c], sealed(S)); put(m.ctl[c], K); inputs(c); unit(c, u); }
  // Whatever happens in this place: every wire of it, switches included, can have any value.
  void anything(int c) { for (size_t i = 2; i < n.op.size(); i++) if (n.dom[i] % 4 == c) v[i] = s.var(); }
  void run() { for (int i : m.order) if (v[i] < 0) v[i] = s.gate(n.op[i], v[n.a[i]], v[n.b[i]]); }
  V next(const V &regs) const { V r; for (int x : regs) r.push_back(v[n.d[m.place_of.at(x)]]); return r; }
  // The rules alone, from S: one copy without any protection; the bad place may vote as it likes.
  V rules(int bad, int its_vote, bool hold, V &orders) {
    Net r; Pins p; V w; auto some = [&](int k) { V q; while (k--) { q.push_back(r.add(PIN, 0, 0)); w.push_back(q.back()); } return q; };
    p.alert = some(1)[0]; p.valid = some(1)[0]; p.walk = some(1)[0]; p.kind = some(3); p.idx = some(IB); p.data = some(32); p.walk2 = some(1)[0]; p.alert2 = some(1)[0];
    V reg; for (int i = 0; i < BITS; i++) reg.push_back(r.add(PIN, 0, 0)); const int vote = r.add(PIN, 0, 0);
    const Half h = decide(r, split(reg), p); V judge(3, h.dec); if (bad >= 0) judge[bad] = vote; Orders o; const V d = join(follow(r, h, p, judge, o));
    V x(r.op.size(), 0); x[1] = 1; for (int i = 0; i < MISSION; i++) x[w[i]] = in[i]; for (int i = 0; i < BITS; i++) x[reg[i]] = S[i]; x[vote] = its_vote;
    for (size_t i = 2; i < r.op.size(); i++) if (r.op[i] <= XOR) x[i] = s.gate(r.op[i], x[r.a[i]], x[r.b[i]]);
    V out; for (int i = 0; i < BITS; i++) out.push_back(hold ? S[i] : x[d[i]]);
    orders = hold ? V{0, 0, 0} : V{x[o.save], x[o.restore], x[o.img]};
    // A new circuit is a new judge: the exclusion of the old one goes.
    int at = 0;
    for (auto &f : FIELDS) {
      const std::string name = f.name;
      for (int z = 0; z < 3; z++) {
        if (name == "out") out[at + z] = s.both(out[at + z], K[33 + z] ^ 1);
        if (name == std::string("dis") + char(48 + z)) for (int b = 0; b < 2; b++) out[at + b] = s.both(out[at + b], K[33 + z] ^ 1);
      }
      at += f.width;
    }
    return out;
  }
  int voice(int x, int y, int z, int tx, int ty, int tz) {  // the rule for who listens
    const int all = s.both(tx, s.both(ty, tz)), pair = s.either(s.both(tx, ty), s.both(tz, s.either(tx, ty))), two = s.both(all ^ 1, pair), one = s.both(all ^ 1, two ^ 1);
    const int maj = s.either(s.both(x, y), s.both(z, s.either(x, y))), same = s.both(s.either(x, tx ^ 1), s.both(s.either(y, ty ^ 1), s.either(z, tz ^ 1)));
    const int any = s.either(s.both(x, tx), s.either(s.both(y, ty), s.both(z, tz)));
    return s.either(s.both(all, maj), s.either(s.both(two, same), s.both(one, any)));
  }
};
// Can some bits be wrong while every column still adds up to zero? 0 no, 1 yes, 2 no answer.
static std::mutex show_lock;
static char hard_question(const Sym &s, const std::vector<V> &col, int fault = 0, const V *names = nullptr, const V *want = nullptr, bool any = false, const V *zero = nullptr) {  // any: only ask whether the columns can add up
  z3::context c; z3::solver q(c); z3::params set(c); set.set("timeout", unsigned(getenv("WAIT") ? atoi(getenv("WAIT")) : 10000)); q.set(set); std::map<int, z3::expr> made;
  std::function<z3::expr(int)> node = [&](int id) -> z3::expr {
    auto k = made.find(id); if (k != made.end()) return k->second; const Sym::Node &e = s.node[id]; z3::expr r = c.bool_val(false);
    auto lit = [&](int x) { z3::expr y = node(x >> 1); return x & 1 ? !y : y; };
    if (e.kind == 1) r = c.bool_const(("x" + std::to_string(id)).c_str()); if (e.kind == 2) r = lit(e.a) && lit(e.b); if (e.kind == 3) for (int i : e.set) r = r != node(i);
    made.emplace(id, r); return r;
  };
  for (auto &a : s.assume) { z3::expr r = c.bool_val(false); const Sym::Node &e = s.node[a.first]; auto lit = [&](int x) { z3::expr y = node(x >> 1); return x & 1 ? !y : y; }; if (e.kind == 2) { r = lit(e.a) && lit(e.b); q.add(r == c.bool_val(a.second & 1)); } }
  z3::expr some = c.bool_val(false); for (auto &w : col) { z3::expr sum = c.bool_val(false); for (int x : w) { z3::expr y = node(x >> 1); if (x & 1) y = !y; sum = sum != y; some = some || y; } if (!w.empty()) q.add(!sum); }
  if (zero) for (int x : *zero) { z3::expr y = node(x >> 1); q.add(x & 1 ? y : !y); }
  if (!any) q.add(some); const auto a = q.check();
  if (a == z3::sat && names) {  // the case found: value of the wire, and for each wrong bit its place, its value and the right one
    std::lock_guard<std::mutex> g(show_lock); const z3::model md = q.get_model(); auto val = [&](int x) { z3::expr y = node(x >> 1); return int(md.eval(y, true).is_true()) ^ (x & 1); };
    printf("    wire %d;", val(fault)); int told = 0; for (size_t i = 0; i < names->size(); i++) if ((*names)[i] && val((*names)[i])) if (told++ < 14) printf(" %zu(%d)", i, val((*want)[i])); printf(" wrong bits %d\n", told);
  }
  const int unused = 0; (void)unused; return a == z3::unsat ? 0 : a == z3::sat ? 1 : 2;
}
static long differ(const V &x, const V &y) { long k = x.size() != y.size(); for (size_t i = 0; i < std::min(x.size(), y.size()); i++) k += x[i] != y[i]; return k; }
static const char *SHOW[] = {"stage", "fin", "reset", "pend", "done", "stopped", "arr0", "arr1"};
template <class F> static void share(size_t jobs, F work) {
  std::atomic<size_t> next{0}; std::vector<std::thread> pool;
  for (int t = 0; t < 44; t++) pool.emplace_back([&] { for (size_t j; (j = next++) < jobs;) work(j); });
  for (auto &t : pool) t.join();
}

// One place does anything at all, the other two are sound: after a cycle those two still agree, on what the rules say,
// their control too, and who listens hears them. Cases: does what the bad place shows fit its parity; what its voice claims.
static void containment(const Arbiter &m) {
  struct Job { int c, mode, fit, says, ux, uy; }; std::vector<Job> jobs; std::atomic<long> bad[6] = {}; std::mutex lock; int told = 0;
  for (int c = 0; c < 3; c++) for (int mode : {IDLE + 0, IDLE - 1, GAPS + 0, GAPS + 100, GAPS + 200, TEST0 + c}) for (int k = 0; k < 4; k++) for (int u = 0; u < 9; u++) jobs.push_back({c, mode, k & 1, k >> 1, u % 3, u / 3});
  share(jobs.size(), [&](size_t j) {
    Job q = jobs[j]; const bool asked = q.mode < 0; if (asked) q.mode = IDLE; const int a = (q.c + 1) % 3, b = (q.c + 2) % 3; Proof p(m); if (q.mode >= 100) { p.gap = q.mode / 100; q.mode = GAPS; } p.common(q.mode, false); p.start = asked; p.sane(a, b, true); p.sound(a, q.ux); p.sound(b, q.uy); p.anything(q.c);
    V sent; for (int x : m.sent[q.c]) sent.push_back(p.v[x]);
    const int f = p.fits(sent); p.s.assume[f >> 1] = q.fit ^ (f & 1);
    const Seen &z = m.seen[q.c]; p.v[z.fits] = q.says; p.v[z.agree] = q.says; p.run();
    const bool hold = asked || q.mode >= GAPS; V orders; const int vote = p.s.both(p.v[m.votes[q.c][0]], p.v[m.votes[q.c][1]]); const V want = p.sealed(p.rules(q.c, vote, hold, orders)); long k[6] = {};
    k[0] = differ(p.next(m.regs[a]), want); k[1] = differ(p.next(m.regs[b]), want); k[2] = differ(p.next(m.ctl[a]), p.next(m.ctl[b]));
    { const V z = p.next(m.ctl[a]); k[2] += p.accused(z, a) + p.accused(z, b) + (z[p.slot(a, b)] != 0) + (z[p.slot(b, a)] != 0) + (z[p.slot(q.c, a)] != z[p.slot(q.c, b)]) + (p.s.both(z[1], z[2]) != 0) + (p.s.both(z[0] ^ 1, z[1]) != 0) + (p.s.both(z[0] ^ 1, z[2]) != 0) + (p.s.both(z[0], z[33]) != 0) + (p.s.both(z[0], z[34]) != 0) + (p.s.both(z[0], z[35]) != 0);  // a new copy is announced only when no test is running
      for (int x : {a, b}) for (int l = 0; l < 6; l++) k[2] += p.next(m.lane[x])[l] != p.v[m.lane[x][l]]; }  // neither is replaced; the copy number is never 3
    const Seen *w[3] = {&m.seen[a], &m.seen[b], &z};
    auto heard = [&](auto pick, bool order) { int x[3], y[3]; for (int i = 0; i < 3; i++) { x[i] = p.v[pick(*w[i])]; y[i] = p.v[order ? w[i]->agree : w[i]->fits]; } return p.voice(x[0], x[1], x[2], y[0], y[1], y[2]); };
    int at = 0;
    for (auto &fd : FIELDS) { for (auto name : SHOW) if (!strcmp(name, fd.name)) for (int i = 0; i < fd.width; i++) k[3] += heard([&](const Seen &x) { return x.s.at(name)[i]; }, false) != p.S[at + i]; at += fd.width; }
    k[4] = (heard([](const Seen &x) { return x.o.save; }, true) != orders[0]) + (heard([](const Seen &x) { return x.o.restore; }, true) != orders[1]) + (heard([](const Seen &x) { return x.o.img; }, true) != orders[2]);
    for (int i = 0; i < 2; i++) k[5] += (p.v[w[i]->fits] != 1) + (p.v[w[i]->agree] != 1);
    long sum = 0; for (int i = 0; i < 6; i++) { bad[i] += k[i]; sum += k[i]; }
    if (sum) { std::lock_guard<std::mutex> g(lock); if (told++ < 12) printf("  bad place %d, %s, fits %d, claims %d: state %ld %ld, control %ld, heard %ld, orders %ld, trusted %ld\n", q.c, MODE[q.mode], q.fit, q.says, k[0], k[1], k[2], k[3], k[4], k[5]); }
  });
  printf("containment, %zu cases: wrong wires in the next state of the two sound copies %ld, in their control %ld, in what the world hears %ld, in the orders %ld, in the trust %ld\n", jobs.size(), bad[0] + bad[1], bad[2].load(), bad[3].load(), bad[4].load(), bad[5].load());
}
// A sound circuit with anything in its registers (a new spare is a special case) between two that agree: after one cycle it is like them.
static void recovery(const Arbiter &m) {
  struct Job { int c, mode, fit, u; }; std::vector<Job> jobs; std::atomic<long> bad{0};
  for (int c = 0; c < 3; c++) for (int mode : {IDLE + 0, GAPS + 0, GAPS + 100, GAPS + 200}) for (int fit = 0; fit < 2; fit++) for (int u = 0; u < 3; u++) jobs.push_back({c, mode, fit, u});
  share(jobs.size(), [&](size_t j) {
    Job q = jobs[j]; const int a = (q.c + 1) % 3, b = (q.c + 2) % 3; Proof p(m); if (q.mode >= 100) { p.gap = q.mode / 100; q.mode = GAPS; } p.common(q.mode, false); p.sound(a, 0); p.sound(b, 0); p.sound(q.c, q.u);
    const V r = p.vars(BITS + 64); p.put(m.regs[q.c], r); p.put(m.ctl[q.c], p.vars(39)); const int f = p.fits(r); p.s.assume[f >> 1] = q.fit ^ (f & 1); p.run();
    const long k = differ(p.next(m.regs[q.c]), p.next(m.regs[a])) + differ(p.next(m.ctl[q.c]), p.next(m.ctl[a])) + differ(p.next(m.regs[a]), p.next(m.regs[b]));
    if (k) printf("  place %d, %s, fits %d: %ld wires\n", q.c, MODE[q.mode], q.fit, k);
    bad += k;
  });
  printf("recovery of a sound circuit with any content, in one cycle, %zu cases: %ld wires wrong\n", jobs.size(), bad.load());
}
// Fault of one wire. The wires of the bad place may be anything, except that the registers that the others see are the
// agreed state or do not fit (kept true by "single" below). One copy, a, is under test and may show anything; b is alone
// to keep the state: it keeps it, nobody hears anything else, the two sound controls agree and do not accuse b.
static void alone(const Arbiter &m) {
  long bad = 0, cases = 0;
  for (int gap = -1; gap < 3; gap++)  // -1: a is under test; 0 to 2: a has just been tested, does not fit, and must come back
  for (int a = 0; a < 3; a++) for (int side = 1; side < 3; side++) for (int same = 0; same < 2; same++) for (int says = 0; says < 2; says++) {
    if (gap >= 0 && gap != a) continue;
    const int b = (a + side) % 3, c = 3 - a - b; Proof p(m); p.gap = a; p.common(gap < 0 ? TEST0 + a : GAPS + 0, true); p.sane(b, a, false); if (gap >= 0) p.sane(a, b, true); else p.K[24 + a] = p.K[27 + a] = p.K[33 + a] = 0;
    p.sound(b, 0); p.sound(a, 0); const V r = p.vars(BITS + 64); p.put(m.regs[a], r); if (gap >= 0) { const int f = p.fits(r); p.s.assume[f >> 1] = f & 1; } p.anything(c);
    if (same) p.put(m.sent[c], p.sealed(p.S)); else { V x; for (int i : m.sent[c]) x.push_back(p.v[i]); const int f = p.fits(x); p.s.assume[f >> 1] = f & 1; }
    p.v[m.seen[c].fits] = p.v[m.seen[c].agree] = says; p.run(); cases++; V orders; const V want = p.sealed(p.rules(-1, 0, true, orders)); long k[5] = {};
    k[0] = differ(p.next(m.regs[b]), want) + (gap >= 0 ? differ(p.next(m.regs[a]), want) : 0); k[1] = differ(p.next(m.ctl[a]), p.next(m.ctl[b]));
    k[2] = (gap < 0 && (p.v[m.seen[a].fits] != 0 || p.v[m.seen[a].agree] != 0)) + (p.v[m.seen[b].fits] != 1) + (p.v[m.seen[b].agree] != 1) + (p.v[m.seen[b].o.save] != 0) + (p.v[m.seen[b].o.restore] != 0);
    const V shown = p.sealed(p.S); for (int i = 0; i < BITS; i++) k[3] += p.v[m.sent[b][i]] != shown[i];
    const V z = p.next(m.ctl[b]); k[4] = p.accused(z, b) + p.accused(z, a) + (z[p.slot(b, a)] != p.K[p.slot(b, a)] && gap < 0);  // b, not under test, is accused of nothing; a neither, but for what the watchers say (see "replay")
    for (int x : {a, b}) for (int l = 0; l < 6; l++) k[4] += p.next(m.lane[x])[l] != p.v[m.lane[x][l]];
    for (long x : k) bad += x; if (k[0] + k[1] + k[2] + k[3] + k[4]) printf("  copy %d %s, %d alone, same %d, says %d: state %ld, control %ld, trust %ld, shown %ld, accused %ld\n", a, gap < 0 ? "under test" : "just tested", b, same, says, k[0], k[1], k[2], k[3], k[4]);
  }
  printf("one copy under test or just tested, one with any single fault, one sound, %ld cases: %ld wires wrong\n", cases, bad);
}
// Reset: what a reset copy shows does not fit, also with one more wrong wire (so it is among the cases of "containment" and "alone"); with all three reset, the first state in one cycle.
static void resets(const Arbiter &m) {
  long bad = 0; const V first = first_values();
  for (int c = 0; c < 3; c++) { Proof p(m); V r; for (int x : m.regs[c]) r.push_back(m.n.init[m.place_of.at(x)]); bad += p.fits(r) != 0; for (int &b : r) { b ^= 1; bad += p.fits(r) != 0; b ^= 1; } }
  Proof p(m); p.quiet_rom = true; p.common(IDLE, false); p.start = 0; p.K.assign(39, 0); for (int c = 0; c < 3; c++) { p.sound(c, 0); V r; for (int x : m.regs[c]) r.push_back(m.n.init[m.place_of.at(x)]); p.put(m.regs[c], r); } p.run();
  const V want = p.sealed(first); for (int c = 0; c < 3; c++) bad += differ(p.next(m.regs[c]), want) + differ(p.next(m.ctl[c]), V(39, 0));
  printf("reset of one copy and power on: %ld wrong\n", bad);
}
// One wire of the switch of place c has any value: what the others see of a sound copy is its state or does not fit; of one that looks broken, it does not fit.
static void switches(const Arbiter &m) {
  const Net &n = m.n; long bad = 0, cases = 0;
  for (int c = 0; c < 3; c++) for (int u = 0; u < 3; u++) for (int broken = 0; broken < 2; broken++) {
    Proof p(m); p.common(IDLE, false); for (int i = 0; i < 3; i++) p.sound(i, u); V state = p.sealed(p.S); if (broken) { state.assign(BITS + 64, 0); state[BITS + 1] = 1; } p.put(m.regs[c], state); p.run();
    std::vector<V> users(n.op.size()); for (int i : m.order) if (n.dom[i] >= 8 && n.dom[i] % 4 == c) { users[n.a[i]].push_back(i); if (n.op[i] != NOT) users[n.b[i]].push_back(i); }
    std::vector<V> at(n.op.size()); for (int i = 0; i < BITS + 64; i++) at[m.sent[c][i]].push_back(i);
    for (int f : m.nodes[c]) if (n.dom[f] >= 8) for (int val = 0; val < 2; val++) {
      if (p.v[f] == val) continue; cases++; std::map<int, int> now; now[f] = val; std::set<int> todo(users[f].begin(), users[f].end()); auto get = [&](int i) { auto k = now.find(i); return k == now.end() ? p.v[i] : k->second; };
      while (!todo.empty()) { const int i = *todo.begin(); todo.erase(todo.begin()); const int z = p.s.gate(n.op[i], get(n.a[i]), get(n.b[i])); if (z != p.v[i] && i != f) { now[i] = z; todo.insert(users[i].begin(), users[i].end()); } }
      V seen; int wrong = 0; for (int i = 0; i < BITS + 64; i++) { seen.push_back(get(m.sent[c][i])); wrong += seen[i] != state[i]; }
      if (!broken && wrong < 2) continue;  // at most one wrong bit
      bad += p.fits(seen) != 0;
    }
  }
  printf("one wire of a switch with any value, %ld cases: %ld fit and are wrong\n", cases, bad);
}
// The whole test of a sound copy, with the real pattern memories, from any state, whatever the third place does: the watcher never complains.
static void replay(Arbiter &m, int patterns) {
  make_rom(m, patterns); const Net &n = m.n; const int steps = m.rom[0].size() / 3; std::atomic<long> bad{0}, loose{0}, seen{0};
  share(6, [&](size_t j) {
    const int a = j / 2, b = (a + 1 + j % 2) % 3, c = 3 - a - b; V regs; std::vector<char> need(n.op.size(), 0); V todo = {m.complaint[b]}; for (int x : m.regs[a]) todo.push_back(n.d[m.place_of.at(x)]);
    while (!todo.empty()) { const int i = todo.back(); todo.pop_back(); if (need[i]) continue; need[i] = 1; if (n.op[i] <= XOR) { todo.push_back(n.a[i]); if (n.op[i] != NOT) todo.push_back(n.b[i]); } }
    V order; for (int i : m.order) if (need[i]) order.push_back(i);
    for (int k = 0; k < steps; k++) {
      Proof p(m); p.common(TEST0 + a, true); p.sound(a, 0); p.sound(b, 0); for (size_t i = 2; i < n.op.size(); i++) if (n.dom[i] % 4 == c && need[i]) p.v[i] = p.s.var();
      if (k) { for (int &x : regs) if (x == -2) x = p.s.var(); p.put(m.regs[a], regs); }
      for (int x : {a, b}) { for (int i : m.tp[x].word()) if (n.op[i] == PIN) p.v[i] = 0; p.v[m.tp[x].begin[0]] = 0; for (int i : m.rom[x][a * steps + k]) p.v[i] = 1; }
      for (int i : order) if (p.v[i] < 0) p.v[i] = p.s.gate(n.op[i], p.v[n.a[i]], p.v[n.b[i]]);
      seen++; if (p.v[m.complaint[b]] != p.v[m.tp[b].flags[0]]) {  // some patterns ask for a complaint
        if (bad++ < 12) printf("  copy %d under test, %d watching, step %d: may complain%s, registers unknown %d\n", a, b, k, p.v[m.complaint[b]] == 1 ? " for sure" : "", int(std::count_if(regs.begin(), regs.end(), [](int x) { return x > 1; }))); }
      regs = p.next(m.regs[a]); for (int &x : regs) if (x > 1) { loose++; x = -2; }  // not fixed by the patterns: anything, in the next step
    }
    V last(BITS + 64, 0); last[BITS + 1] = 1; if (regs != last) { bad++; printf("  copy %d: not broken at the end of its test\n", a); }
  });
  printf("test of a sound copy, any state before, any third place, %ld steps: %ld complaints possible, %ld registers not fixed by the patterns\n", seen.load(), bad.load(), loose.load());
}
// One wire of copy c has any value, new in every cycle. "Good" = the others see the agreed state in c, or something that does not fit.
//   strict: good stays good while the work stands still (request, gaps, tests of the others; also with a just tested copy that does not fit);
//   work:   good stays good while the work goes on, with any input;
//   heal:   while the work stands still, from any content at all, c becomes good in one cycle;
//   after:  at the end of its own test c does not fit.
// Needed for every wire: strict; work or heal; after or heal.
enum { STRICT, WORK, HEAL, AFTER, KINDS };
static void single(const Arbiter &m) {
  const Net &n = m.n; std::vector<V> users(n.op.size()); for (int i : m.order) { users[n.a[i]].push_back(i); if (n.op[i] != NOT) users[n.b[i]].push_back(i); }
  struct Job { int c, need, special, mode, same, part; }; std::vector<Job> jobs; enum { PARTS = 240 };  // special: which other copy is under test (1, 2) or just tested (3, 4)
  const char *copy = getenv("COPY"), *few = getenv("FEW");  // to split the work: one copy only; one part in FEW
  for (int part = 0; part < PARTS; part++) for (int c = 0; c < 3; c++) { if ((copy && atoi(copy) != c) || (few && part % atoi(few))) continue;
    for (int same = 0; same < 2; same++) {
      jobs.push_back({c, STRICT, 0, IDLE, same, part}); jobs.push_back({c, STRICT, 0, GAPS, same, part}); jobs.push_back({c, WORK, 0, IDLE, same, part});
      for (int k = 1; k < 5; k++) jobs.push_back({c, STRICT, k, k < 3 ? TEST0 + (c + k) % 3 : GAPS + 0, same, part});
    }
    jobs.push_back({c, HEAL, 0, IDLE, 2, part}); jobs.push_back({c, HEAL, 0, GAPS, 2, part}); jobs.push_back({c, AFTER, 0, TEST0 + c, 2, part});
  }
  std::atomic<long> cases{0}, plain{0}, asked{0}; std::mutex lock; std::atomic<int> finished{0}; std::set<int> bad[KINDS], unknown; int told = 0; const char *only = getenv("NODE");
  std::atomic<bool> over{false}; std::atomic<long> spent{0}, steps{0}; std::thread watch([&] { for (int i = 1; !over; i++) { std::this_thread::sleep_for(std::chrono::seconds(1)); if (i % 15 == 0) fprintf(stderr, "%d s: jobs %d of %zu, wires %ld, solver %ld (%ld s in all threads), cases looked at %ld\n", i, int(finished), jobs.size(), cases.load(), asked.load(), spent.load() / 1000, steps.load()); } });
  // The second round is only for the wires that "heal" does not settle.
  std::vector<Job> late; { std::vector<Job> soon; for (auto &q : jobs) (q.need == WORK || q.need == AFTER ? late : soon).push_back(q); jobs = soon; } std::set<int> left;
  for (int round = 0; round < 2; round++) { if (round) { left = bad[HEAL]; finished = 0; jobs = late; if (left.empty()) break; }
  share(jobs.size(), [&](size_t j) {
    const Job q = jobs[j]; const int x = (q.c + (q.special ? (q.special - 1) % 2 + 1 : 1)) % 3, y = 3 - q.c - x;
    Proof p(m); p.quiet_rom = true; p.common(q.mode, q.need != WORK); if (q.mode == IDLE) p.start = q.need != WORK; if (q.need == AFTER) p.watch[77] = 1;
    p.sound(x, 0); p.sound(y, 0); p.sound(q.c, 0); p.put(m.ctl[q.c], p.vars(39));
    if (q.special) { const V r = p.vars(BITS + 64); p.put(m.regs[x], r); if (q.special > 2) { const int f = p.fits(r); p.s.assume[f >> 1] = f & 1; } }
    if (q.same != 1) { const V r = p.vars(BITS + 64); p.put(m.regs[q.c], r); const int f = p.fits(r); if (q.need != AFTER) p.s.assume[f >> 1] = (q.same == 2) ^ (f & 1); }
    p.run(); const bool hold = q.need != WORK; V orders; const V &r = m.regs[q.c];
    auto vote = [&](const V &v) { return p.s.both(v[m.votes[q.c][0]], v[m.votes[q.c][1]]); }; const int first_vote = vote(p.v); const V first_want = q.need == AFTER ? V(BITS + 64, 0) : p.sealed(p.rules(q.c, first_vote, hold, orders));
    if (const long wrong = q.need == AFTER ? 0 : differ(p.next(r), first_want)) { std::lock_guard<std::mutex> g(lock); printf("  copy %d, need %d, special %d, %s, same %d: %ld wires wrong without any fault\n", q.c, q.need, q.special, MODE[q.mode], q.same, wrong); bad[STRICT].insert(0); return; }
    std::vector<V> goes(n.op.size()); for (size_t i = 0; i < r.size(); i++) goes[n.d[m.place_of.at(r[i])]].push_back(i);
    V base = p.v; std::vector<char> waits(n.op.size(), 0), fixed(n.op.size(), 0); const V &mine = m.nodes[q.c]; const Arbiter::Twin &tw = m.twin[q.c];
    std::vector<std::pair<int, int>> trail; std::vector<int> heap, pins; V zero;  // zero: formulas that are 0 in the case looked at
    auto set = [&](int i, int z) { if (z == base[i]) return; trail.push_back({i, base[i]}); base[i] = z; for (int u : users[i]) if (!waits[u] && !fixed[u]) { waits[u] = 1; heap.push_back(u); std::push_heap(heap.begin(), heap.end(), std::greater<int>()); } };
    auto fix = [&](int i, int z) { if (!fixed[i]) { fixed[i] = 1; pins.push_back(i); } set(i, z); };
    auto settle = [&] { while (!heap.empty()) { std::pop_heap(heap.begin(), heap.end(), std::greater<int>()); const int i = heap.back(); heap.pop_back(); waits[i] = 0; if (!fixed[i]) set(i, p.s.gate(n.op[i], base[n.a[i]], base[n.b[i]])); } };
    auto back = [&](size_t t, size_t f, size_t z) { while (trail.size() > t) { base[trail.back().first] = trail.back().second; trail.pop_back(); } while (pins.size() > f) { fixed[pins.back()] = 0; pins.pop_back(); } zero.resize(z); };
    // Two rows of wires are equal in this case: write the second as the first. The wire at fault keeps its value.
    auto same = [&](const V &to, const V &from, int f) { for (int i = 0; i < BITS; i++) { const int g = to[i]; if (base[g] == base[from[i]]) continue; zero.push_back(p.s.odd(base[g], base[from[i]])); if (g != f && g > 1) fix(g, base[from[i]]); } };
    for (size_t k = q.part; k < mine.size(); k += PARTS) {
      const int f = mine[k]; if ((m.hard[f] && n.op[f] != PIN) || (only && atoi(only) != f) || (round && !left.count(f))) continue;
      cases++; const bool own = n.op[f] == REG && m.place_of.at(f) < 3 * (BITS + 64); const int bit = own ? m.place_of.at(f) % (BITS + 64) : -1;
      for (int u = 0; u < 2; u++) {  // the wire is 0, the wire is 1
        if (own && q.same != 1) { if (u) continue; fixed[f] = 1; pins.push_back(f); }  // a register with any content already has any value
        else { if (base[f] == u) continue; fix(f, u); }
        settle(); int leaves = 0;
        // One case; if its formulas do not settle it, two cases: a view of a copy fits or not, two views are equal or not.
        std::function<char(bool)> look = [&](bool compared) -> char {
          steps++; settle(); auto dead = [&] { for (int z : zero) if (z == 1) return true; return false; }; if (dead()) return 0;
          if (!compared && q.need != AFTER && (f < tw.lo || f >= tw.hi) && f != tw.well && base[tw.quiet] == 1) {
            // The gates that compare the two computations are sound: if the copy is not to look broken, the two are equal.
            if (base[tw.well] > 1) { const size_t a = trail.size(), b = pins.size(), c = zero.size(); const int g = n.a[tw.well], now = base[g]; zero.push_back(now ^ 1); fix(g, 1); fix(tw.well, 0); const char one = look(true); back(a, b, c); if (one) return one; }
            if (base[tw.well] == 0) return look(true);
            fix(n.a[tw.well], 0); // where a pattern wire turns a bit, the comparison takes "opposite" for "equal"
            for (int i = 0; i < BITS; i++) { const int g = tw.two[i], turn = base[tw.flip[i]]; if (turn > 1) continue; const int want2 = base[tw.one[i]] ^ turn; if (base[g] == want2) continue; zero.push_back(p.s.odd(base[g], want2)); if (g != f && g > 1) fix(g, want2); }
            fix(tw.well, 1); settle(); for (int g : {tw.still, tw.over}) if (base[g]) zero.push_back(base[g]); if (dead()) return 0; compared = true;
          }
          if (compared && fixed[tw.well] && base[tw.well] == 1 && (base[tw.still] == 1 || base[tw.over] == 1)) return 0;
          if (f != tw.well && !fixed[tw.well] && base[tw.well] > 1) {  // looks broken, does not
            const int now = base[tw.well]; for (int val = 0; val < 2; val++) { const size_t a = trail.size(), b = pins.size(), c = zero.size(); zero.push_back(now ^ val); fix(tw.well, val); if (n.a[tw.well] != f) fix(n.a[tw.well], !val); const char one = look(compared); back(a, b, c); if (one) return one; }
            return 0;
          }
          const int now_vote = vote(base); const V want = hold || now_vote == first_vote ? first_want : p.sealed(p.rules(q.c, now_vote, hold, orders)); V apart(BITS + 64, 0);
          for (size_t i = 0; i < r.size(); i++) { const int got = base[n.d[m.place_of.at(r[i])]]; if (got != want[i]) apart[i] = p.s.odd(got, want[i]); }
          if (zero.size()) { std::set<int> known0(zero.begin(), zero.end()); for (int &a : apart) if (known0.count(a)) a = 0; else if (known0.count(a ^ 1)) a = 1; }  // what is known to be 0 in this case
          if (own) apart[bit] = p.s.var();  // the register is the bad wire: others will see any value in it
          std::vector<V> col(64); size_t most = 0; for (int i = 0; i < BITS + 64; i++) if (apart[i]) { V &w = col[i < BITS ? column(i, 8) : i - BITS]; w.push_back(apart[i]); most = std::max(most, w.size()); }
          if (q.need == AFTER) { col[0].push_back(1); for (auto &w : col) if (p.s.tree(true, w, 0) == 1) return 0; }  // what fits has an odd first column
          else { for (auto &w : col) if (p.s.tree(true, w, 0) == 1) return 0; if (most < 2) return 0; }  // at most one wrong bit for each parity bit: it cannot fit
          for (int kind = 0; kind < 2; kind++) for (int e = 0; e < 2; e++) for (int z = 0; z < 3; z++) {
            const int g = kind ? tw.differ[e][z] : tw.fit[e][z], now = base[g]; if (now < 2 || fixed[g]) continue;
            if (kind && f >= tw.begin[e][z] && f < tw.end[e][z]) continue;
            char worst = 0;
            for (int val = 0; val < 2 && !worst; val++) {
              const size_t a = trail.size(), b = pins.size(), c = zero.size(); zero.push_back(now ^ val);
              for (int e2 = 0; e2 < 2; e2++) for (int z2 = 0; z2 < 3; z2++) for (int g2 : {tw.fit[e2][z2], tw.differ[e2][z2]}) if (base[g2] >> 1 == now >> 1 && g2 != f) fix(g2, val ^ ((base[g2] ^ now) & 1));
              if (kind && !val) { const V &one = tw.from[z], &two = tw.from[(z + 1) % 3]; int k1 = 0, k2 = 0; for (int i = 0; i < BITS; i++) { k1 += base[one[i]] == p.S[i]; k2 += base[two[i]] == p.S[i]; } if (k1 >= k2) same(two, one, f); else same(one, two, f); }
              worst = look(compared); back(a, b, c);
            }
            return worst;
          }
          asked++; leaves++;
          if (getenv("LEAF")) {
            std::lock_guard<std::mutex> g(show_lock); int few = 0, consts = 0; for (int x : apart) few += x != 0, consts += x == 1; printf("leaf: node %d = %d, need %d special %d %s same %d; apart %d (%d sure), zero %zu, quiet %d well %d still %d over %d |", f, u, q.need, q.special, MODE[q.mode], q.same, few, consts, zero.size(), base[tw.quiet], base[tw.well], base[tw.still], base[tw.over]);
            for (int e = 0; e < 2; e++) for (int z = 0; z < 3; z++) printf(" %d/%d", base[tw.fit[e][z]], base[tw.differ[e][z]]); printf(" | who");
            for (int i = 0; i < 3; i++) printf(" %d", base[m.tp[q.c].who[i]]); for (int i = 0; i < 3; i++) printf(" %d", base[m.tp[q.c].who2[i]]); printf("\n");
            int told = 0; for (int i = 0; i < BITS + 64 && told < 3; i++) if (apart[i]) { told++; const auto &e = p.s.node[apart[i] >> 1]; printf("   bit %d kind %d size %zu, first computation %d, second %d, wanted %d\n", i, e.kind, e.set.size(), i < BITS ? base[tw.one[i]] : -1, i < BITS ? base[tw.two[i]] : -1, want[i]); }
          }
          const auto t0 = std::chrono::steady_clock::now(); const char said = hard_question(p.s, col, u, getenv("SHOW") ? &apart : nullptr, &want, q.need == AFTER, &zero);
          spent += std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); return said;
        };
        const char answer = look(false); back(0, 0, 0); if (!leaves) plain++; if (!answer) continue;
        std::lock_guard<std::mutex> g(lock); if (answer == 2) unknown.insert(f); bad[q.need].insert(f);
        if (q.need == STRICT && told++ < 15) printf("  %s: copy %d, special %d, %s, same %d: node %d op %d %s part %d\n", answer == 1 ? "fits and is wrong" : "no answer", q.c, q.special, MODE[q.mode], q.same, f, n.op[f], GROUP[n.group[f]], n.dom[f]);
      }
    }
    finished++;
  }); }
  over = true; watch.join();
  static const char *NEED[] = {"good stays good while all stand still", "good stays good while the work goes on", "any content becomes good in one cycle", "does not fit after its own test"};
  printf("one wire of one copy with any value: %ld wires and situations, %ld settled by the parity alone, %ld by the solver, no answer for %zu wires\n", cases.load(), plain.load(), asked.load(), unknown.size());
  for (int i = 0; i < KINDS; i++) { printf("  %s: not true for %zu wires |", NEED[i], bad[i].size()); std::map<std::string, int> g; for (int f : bad[i]) g[GROUP[n.group[f]]]++; for (auto &w : g) printf(" %s %d,", w.first.c_str(), w.second); printf("\n"); }
  for (int k : {WORK + 0, AFTER + 0}) { V both; std::set_intersection(bad[k].begin(), bad[k].end(), bad[HEAL].begin(), bad[HEAL].end(), std::back_inserter(both)); printf("  wires without \"%s\" and without \"%s\": %zu", NEED[k], NEED[HEAL], both.size()); for (size_t i = 0; i < both.size() && i < 12; i++) printf(" | %d op %d %s part %d", both[i], n.op[both[i]], GROUP[n.group[both[i]]], n.dom[both[i]]); printf("\n"); }
}
// Is the instrument right? (1) formulas against plain values, every gate, random values; (2) one gate of a sound copy changed on purpose:
// the containment must fail, unless that gate only serves the test.
static void instrument(Arbiter &m) {
  const Net &n = m.n; std::mt19937_64 rng(5); std::atomic<long> wrong{0}, compared{0};
  for (int mode : {IDLE + 0, TEST0 + 1}) {
    Proof p(m); p.common(mode, false); for (int c = 0; c < 3; c++) { p.sound(c, c); if (c) p.put(m.regs[c], p.vars(BITS + 64)); } p.run();
    for (int trial = 0; trial < 20; trial++) {
      std::vector<char> x(p.s.node.size(), 0); auto lit = [&](int y) { return x[y >> 1] ^ (y & 1); };
      for (size_t i = 1; i < x.size(); i++) { const auto &e = p.s.node[i]; if (e.kind == 1) x[i] = rng() & 1; else if (e.kind == 2) x[i] = lit(e.a) & lit(e.b); else for (int k : e.set) x[i] ^= x[k]; }
      std::vector<char> w(n.op.size(), 0); w[1] = 1; for (size_t i = 2; i < w.size(); i++) if (n.op[i] > XOR && p.v[i] >= 0) w[i] = lit(p.v[i]);
      for (int i : m.order) { const char a = w[n.a[i]], b = w[n.b[i]]; w[i] = n.op[i] == NOT ? !a : n.op[i] == AND ? a & b : n.op[i] == OR ? a | b : a ^ b; compared++; wrong += w[i] != lit(p.v[i]); }
    }
  }
  printf("formulas against values: %ld gates compared, %ld different\n", compared.load(), wrong.load());
  std::map<std::string, std::pair<int, int>> found; std::mutex lock; V picks; while (picks.size() < 600) { const int i = m.order[rng() % m.order.size()]; if (n.op[i] != NOT && n.dom[i] % 4 == 0) picks.push_back(i); }
  share(24, [&](size_t j) {
    Arbiter bad(m); for (size_t k = j; k < picks.size(); k += 24) {
      const int g = picks[k], old = bad.n.op[g]; bad.n.op[g] = old == AND ? OR : old == OR ? AND : OR; bool seen = false;
      for (int mode : {IDLE + 0, GAPS + 0, TEST0 + 2}) for (int fit = 0; fit < 2 && !seen; fit++) {
        Proof p(bad); p.common(mode, false); p.sane(0, 1, true); p.sound(0, 0); p.sound(1, 0); p.anything(2); V sent; for (int x : bad.sent[2]) sent.push_back(p.v[x]); const int f = p.fits(sent); p.s.assume[f >> 1] = fit ^ (f & 1); p.run();
        const Seen &a = bad.seen[0]; seen = differ(p.next(bad.regs[0]), p.next(bad.regs[1])) || differ(p.next(bad.ctl[0]), p.next(bad.ctl[1])) || p.v[a.fits] != 1 || p.v[a.agree] != 1; for (int l = 0; l < 6; l++) seen |= p.next(bad.lane[0])[l] != p.v[bad.lane[0][l]];
      }
      bad.n.op[g] = old; std::lock_guard<std::mutex> l(lock); auto &w = found[GROUP[n.group[g]]]; w.first++; w.second += seen;
    }
  });
  printf("one gate changed on purpose, containment fails in:"); for (auto &w : found) printf(" %s %d of %d,", w.first.c_str(), w.second.second, w.second.first); printf("\n");
}
// What the proof takes for true about the pattern memories, looked up in the real ones.
static void check_memories(Arbiter &m, int patterns) {
  make_rom(m, patterns); const int steps = m.rom[0].size() / 3; long bad = 0;
  for (int cut = 0; cut < 3; cut++) for (int k = 0; k < steps; k++) {
    V seen[3];
    for (int c = 0; c < 3; c++) {
      const V &w = m.rom[c][cut * steps + k]; bad += w.size() % 2 != 1; const TestPins &p = m.tp[c]; V at = p.expect; for (const V *q : {&p.fit, &p.orders, &p.check, &p.flags}) at.insert(at.end(), q->begin(), q->end());
      for (int i : w) { auto f = std::find(at.begin(), at.end(), i); if (f != at.end()) seen[c].push_back(f - at.begin()); else if (c != cut) bad += i != p.sum[0]; }
      std::sort(seen[c].begin(), seen[c].end()); auto has = [&](int i) { return std::count(seen[c].begin(), seen[c].end(), i) > 0; };
      bad += has(77) != (k == steps - 1); for (int z = 0; z < 3; z++) bad += has(74 + z) != (z != cut);
    }
    bad += seen[(cut + 1) % 3] != seen[(cut + 2) % 3];
    V flags; for (int i : seen[cut]) if (i >= 73) flags.push_back(i); V other; for (int i : seen[(cut + 1) % 3]) if (i >= 73) other.push_back(i); bad += flags != other;
  }
  printf("pattern memories, %d words in each place: %ld facts not true\n", 3 * steps, bad);
}
int main(int argc, char **argv) {
  Arbiter m(8); const std::string what = argc > 1 ? argv[1] : "contenimento"; setvbuf(stdout, nullptr, _IONBF, 0);
  if (what == "contenimento") { check_memories(m, chosen()); containment(m); recovery(m); alone(m); switches(m); resets(m); }
  if (what == "strumento") instrument(m);
  if (what == "prova") replay(m, chosen());
  if (what == "singolo") single(m);
}
