// Arbitro del simulatore Ibex scritto in porte logiche, con guasti in ogni porta (solo dati simulati).
//
// Compilare: C:\msys64\ucrt64\bin\g++ -O3 -march=native -std=c++17 arbitro.cpp -o arbitro.exe
// Uso:       arbitro.exe check | size | dump progetto prove | campaign [punti per porta [progetto]]     (scrive righe JSON)
//
// The arbiter keeps turn, stage, watchdog, waiting values and outputs, compares the two paths and
// decides (see reaction.h of fpga-fi-docker). Here it is a netlist of two-input gates and flip-flops,
// reduced to 8 outputs, 4 stages and a walk of 32 cycles. The processors and memories around it are a
// small behavioural model. Designs:
//   1 one arbiter
//   2 three copies, one voter shared by all
//   3 three copies, each with its own voter
//   4 like 3, and a copy that does not fit its 64 parity bits is left out; if none fits all starts again
//   5 like 4, and a last voter in front of the receiver, made of gates too
//   6 like 4, but each copy votes, decides and computes twice: the parity bits come from the second
//     result, so a copy that computes wrongly does not fit and leaves itself out. It also tells the
//     receiver whether its registers and its orders can be trusted.
//   7 like 6, with a self-test: while the work is paused one copy at a time leaves service and is fed
//     prepared patterns; the other two hold the state and compare its registers and orders with the
//     expected ones. A copy is replaced only if a second round accuses it again. Patterns and order of the steps come from outside (not made of gates here).
//   8 like 7, but the control of the self-test (state in three copies, voted by each), the choice of the
//     spare (two per copy) and the switches that connect it are made of gates too; the patterns are in a
//     memory of each place, with faults of its own; every copy has its own clock and reset. Command: eight
//     check | once N | stuck | whole | clocks N | rom N | worn N.
// Set THREADS to limit the threads.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
typedef uint64_t W;
typedef std::vector<int> V;
// Sizes. The defaults are the reduced arbiter; ibex-arbitro.cpp builds it as large as a real program needs.
// HELD: values that can wait for the twin; the first OUT of them are outputs, the others are only compared.
#ifndef A_STAGES
#define A_STAGES 4
#define A_OUT 8
#define A_HELD 8
#define A_IDX 3
#define A_WALK 32
#define A_ROUND 5
#define A_LIMIT 100
#define A_SINCE 7
#endif
enum { STAGES = A_STAGES, OUT = A_OUT, HELD = A_HELD, IB = A_IDX, WALK = A_WALK, RB = A_ROUND, RST = 4, LIMIT = A_LIMIT, SB = A_SINCE, MISSION = 40 + IB };
constexpr int bits_for(int n) { return n ? 1 + bits_for(n / 2) : 0; }
enum { CB = bits_for(HELD), NONE = 0 };
static const uint32_t POLY = 0x400007;  // x^32 + x^22 + x^2 + x + 1
static uint32_t scaled(uint32_t v, int k) { while (k--) v = v << 1 ^ (v >> 31 ? POLY : 0); return v; }
enum { PORT, MIRROR, STAGE, MSTAGE, FINISHED };
static const char *GROUP[] = {"input", "register", "voter", "parity", "decision", "next state", "last voter", "self-test", "test control", "spare switch"};
enum { G_IN, G_REG, G_VOTE, G_PAR, G_DEC, G_NEXT, G_LAST, G_TEST, G_CTRL, G_SWITCH, GROUPS };

// ---- the rules, written directly: the reference for the netlist ------------------------------------------
struct In { int alert = 0, valid = 0, kind = 0, idx = 0, walk = 1, walk2 = 1, alert2 = 0; uint32_t data = 0; };  // walk, walk2: the ring of the first and of the second memory closes
struct Ref {
  int stage = 0, fin[2] = {0, 0}, tries = 0, attempts = 0, since = 0, reset = RST, pend = 0, round = 0, done = 0, stopped = 0;
  int arr[2] = {0, 1}, spare = 2, out[3] = {0, 0, 0}, dissent[3] = {0, 0, 0};
  int weak[2] = {0, 0}, blind = 0, count = 0, sum2 = 0; uint32_t sum0 = 0, sum1 = 0;
  bool empty() const { return !count && !sum0 && !sum1 && !sum2; }
  int save = 0, restore = 0, img = 0;  // orders given in the last step
  bool decide(const In &x) const {
    if (done || stopped) return true;
    if (pend) return round != WALK - 1 || (x.walk && x.walk2);
    if (reset) return true;
    if (x.alert || x.alert2 || since == LIMIT) return false;
    const bool second = !fin[1];
    if (!x.valid) return true;
    switch (x.kind) {
      case PORT: return !fin[0];
      case MIRROR: return second;
      case STAGE: return !fin[0] && x.data == (uint32_t)stage + 1 && stage < STAGES && (!fin[1] || empty());
      case MSTAGE: return second && ~x.data == (uint32_t)stage + 1 && stage < STAGES && (!fin[0] || empty());
    }
    return false;
  }
  void step(const In &x, bool go) {  // go: what the judges decided together
    save = restore = img = 0;
    if (done || stopped) return;
    const bool running = !pend && !reset;
    if (!go) {
      restore = 1; const bool named = (running && (x.alert || x.alert2)) || (pend && round == WALK - 1);
      if (attempts == 15) stopped = 1; else attempts++;
      if (running && (x.alert || x.alert2)) {  // both at once: the first path is dealt with, the other will ask again
        const int path = !x.alert;
        std::swap(arr[path], spare); weak[path] = 0;
      }
      if (pend && round == WALK - 1) {  // twice in a row: that memory gives way to the spare one; one exchange at a time
        const bool one = !x.walk && weak[0], two = !x.walk2 && weak[1] && !one;
        if (one) std::swap(arr[0], spare); if (two) std::swap(arr[1], spare);
        if (!x.walk) weak[0] = !one; if (!x.walk2) weak[1] = !two;
      }
      if (tries < 2) tries++; else { tries = 0; stage = 0; img = 1; }
      if (!named && !img) {  // the two paths do not agree and nobody is accused: once again, then the spare unit (processor, counter, guardian) for the first path, then for the second
        if (blind == 1 || blind == 4) { std::swap(arr[0], spare); weak[0] = 0; }  // a restart from the program image keeps what was chosen last
        if (blind == 2 || blind == 6) { std::swap(arr[1], spare); weak[1] = 0; }
        blind = (blind + 1) % 8;
      }
      count = sum0 = sum1 = sum2 = fin[0] = fin[1] = since = pend = round = 0; reset = RST;
      return;
    }
    if (pend) {
      if (round != WALK - 1) { round++; return; }
      pend = 0;
      weak[0] = weak[1] = 0; if (blind == 1) blind = 0; if (++stage == STAGES) done = 1; tries = since = fin[0] = fin[1] = 0; reset = RST; save = 1;
      return;
    }
    if (reset) { reset--; return; }
    since++;
    if (!x.valid) return;
    if (x.kind == PORT || x.kind == MIRROR) { const uint32_t v = x.kind == PORT ? x.data : ~x.data; count += x.kind == PORT ? 1 : -1; sum0 ^= v; sum1 ^= scaled(v, x.idx); sum2 ^= x.idx; }
    if (x.kind == STAGE) { fin[0] = 1; if (fin[1]) pend = 1, round = 0; }
    if (x.kind == MSTAGE) { fin[1] = 1; if (fin[0]) pend = 1, round = 0; }
  }
};

// ---- the netlist ------------------------------------------------------------------------------------------
enum { NOT, AND, OR, XOR, REG, PIN, CONST };
struct Net {
  std::vector<uint8_t> op, group, dom; std::vector<int> a, b;
  std::vector<int> regs, d, init;             // flip-flops, their next values, their first values
  std::map<std::tuple<int, int, int, int>, int> known;
  int now = 0, g = 0;                         // copy and group of the gates being made
  Net() { add(CONST, 0, 0); add(CONST, 0, 0); }
  int add(int o, int x, int y) { op.push_back(o); a.push_back(x); b.push_back(y); group.push_back(g); dom.push_back(now); return op.size() - 1; }
  int gate(int o, int x, int y) {
    if (o != NOT && x > y) std::swap(x, y);
    if (o == NOT && x < 2) return !x;
    if (o == AND) { if (x == 0) return 0; if (x == 1 || x == y) return y; }
    if (o == OR) { if (x == 1) return 1; if (x == 0 || x == y) return y; }
    if (o == XOR) { if (x == 0) return y; if (x == y) return 0; if (x == 1) return gate(NOT, y, 0); }
    auto key = std::make_tuple(o, x, y, now);
    auto k = known.find(key);
    return k != known.end() ? k->second : known[key] = add(o, x, y);
  }
  int inv(int x) { return gate(NOT, x, 0); }
  int both(int x, int y) { return gate(AND, x, y); }
  int either(int x, int y) { return gate(OR, x, y); }
  int odd(int x, int y) { return gate(XOR, x, y); }
  int mux(int s, int x, int y) { return x == y ? x : either(both(s, x), both(inv(s), y)); }
  int maj(int x, int y, int z) { return either(both(x, y), both(z, either(x, y))); }
  int tree(int o, V v, int none) {
    if (v.empty()) return none;
    while (v.size() > 1) { V n; for (size_t i = 0; i < v.size(); i += 2) n.push_back(i + 1 < v.size() ? gate(o, v[i], v[i + 1]) : v[i]); v = n; }
    return v[0];
  }
  int all(const V &v) { return tree(AND, v, 1); }
  int any(const V &v) { return tree(OR, v, 0); }
  V mux(int s, const V &x, const V &y) { V r; for (size_t i = 0; i < x.size(); i++) r.push_back(mux(s, x[i], y[i])); return r; }
  V num(uint32_t v, int n) { V r; for (int i = 0; i < n; i++) r.push_back(v >> i & 1); return r; }
  int is(const V &x, uint32_t v) { V t; for (size_t i = 0; i < x.size(); i++) t.push_back(v >> i & 1 ? x[i] : inv(x[i])); return all(t); }
  int same(const V &x, const V &y) { V t; for (size_t i = 0; i < x.size(); i++) t.push_back(inv(odd(x[i], y[i]))); return all(t); }
  V inc(const V &x) { V r; int c = 1; for (int v : x) { r.push_back(odd(v, c)); c = both(v, c); } return r; }
  V dec(const V &x) { V r; int c = 1; for (int v : x) { r.push_back(odd(v, c)); c = both(inv(v), c); } return r; }
};
// The registers in one flat list; every field is (name, width, first value).
struct Field { const char *name; int width; uint32_t init; };
static const Field FIELDS[] = {{"stage", 3, 0}, {"fin", 2, 0}, {"tries", 2, 0}, {"attempts", 4, 0}, {"since", SB, 0}, {"reset", 3, RST},
  {"pend", 1, 0}, {"round", RB, 0}, {"done", 1, 0}, {"stopped", 1, 0},
  {"arr0", 2, 0}, {"arr1", 2, 1}, {"spare", 2, 2}, {"out", 3, 0}, {"dis0", 2, 0}, {"dis1", 2, 0}, {"dis2", 2, 0},
  {"weak", 2, 0}, {"blind", 3, 0}, {"count", CB, 0}, {"sum2", IB, 0}, {"sum0", 32, 0}, {"sum1", 32, 0}};
static V pack(const Ref &r, int out = 0, int d0 = 0, int d1 = 0, int d2 = 0) {  // the registers, in the order of FIELDS
  const uint32_t f[] = {(uint32_t)r.stage, uint32_t(r.fin[0] | r.fin[1] << 1), (uint32_t)r.tries, (uint32_t)r.attempts, (uint32_t)r.since, (uint32_t)r.reset, (uint32_t)r.pend,
    (uint32_t)r.round, (uint32_t)r.done, (uint32_t)r.stopped,
    (uint32_t)r.arr[0], (uint32_t)r.arr[1], (uint32_t)r.spare, (uint32_t)out, (uint32_t)d0, (uint32_t)d1, (uint32_t)d2, uint32_t(r.weak[0] | r.weak[1] << 1), (uint32_t)r.blind, (uint32_t)r.count, (uint32_t)r.sum2, r.sum0, r.sum1};
  V bits; for (int i = 0; i < 23; i++) for (int b = 0; b < FIELDS[i].width; b++) bits.push_back(int(f[i] >> b & 1)); return bits;
}
typedef std::map<std::string, V> State;
static State split(const V &f) { State s; size_t k = 0; for (auto &x : FIELDS) { s[x.name] = V(f.begin() + k, f.begin() + k + x.width); k += x.width; } return s; }
static V join(const State &s) { V f; for (auto &x : FIELDS) { const V &v = s.at(x.name); f.insert(f.end(), v.begin(), v.end()); } return f; }
static V first_values() { V f; for (auto &x : FIELDS) for (int i = 0; i < x.width; i++) f.push_back(x.init >> i % 32 & 1); return f; }

struct Pins { int alert, valid, walk; V kind, idx, data; int walk2, alert2;
  V all() const { V v = {alert, valid, walk}; for (const V *q : {&kind, &idx, &data}) v.insert(v.end(), q->begin(), q->end()); v.push_back(walk2); v.push_back(alert2); return v; } };
struct Half {  // what a copy knows once it has decided
  State s; int act, running, end, dec, alarm;
  std::array<int, 5> is_kind;
};
// value * a^number: one step for each bit of the number, each step multiplies by a^(2^k) or not.
static V scale(Net &n, V v, const V &number) {
  for (size_t k = 0; k < number.size(); k++) {
    V to[32]; for (int b = 0; b < 32; b++) { const uint32_t w = scaled(1u << b, 1 << k); for (int i = 0; i < 32; i++) if (w >> i & 1) to[i].push_back(v[b]); }
    V r; for (int i = 0; i < 32; i++) r.push_back(n.tree(XOR, to[i], 0)); v = n.mux(number[k], r, v);
  }
  return v;
}

static Half decide(Net &n, const State &s, const Pins &x) {
  n.g = G_DEC;
  Half h; h.s = s;
  h.act = n.inv(n.either(s.at("done")[0], s.at("stopped")[0]));
  const int pend = s.at("pend")[0], f0 = s.at("fin")[0], f1 = s.at("fin")[1], no0 = n.inv(f0), waits = n.any(s.at("reset"));
  h.running = n.both(h.act, n.both(n.inv(pend), n.inv(waits)));
  h.end = n.both(n.both(h.act, pend), n.is(s.at("round"), WALK - 1));
  for (int k = 0; k < 5; k++) h.is_kind[k] = n.both(x.valid, n.is(x.kind, k));
  const V next = n.inc(s.at("stage"));
  h.alarm = n.either(x.alert, x.alert2);
  const int second = n.inv(f1);
  V number; for (int b = 0; b < 32; b++) { const int v = n.odd(x.data[b], h.is_kind[MSTAGE]); number.push_back(n.inv(b < 3 ? n.odd(v, next[b]) : v)); }  // the twin says it inverted
  V sums; for (auto f : {"count", "sum0", "sum1", "sum2"}) sums.insert(sums.end(), s.at(f).begin(), s.at(f).end());
  const int empty = n.inv(n.any(sums));
  int more_stages = 0;
  if (STAGES != 4) { V over; for (int k = STAGES; k < 8; k++) over.push_back(n.is(s.at("stage"), k)); more_stages = n.inv(n.any(over)); }
  const int numbered = n.both(n.all(number), STAGES == 4 ? n.inv(s.at("stage")[2]) : more_stages);
  V right = {n.both(h.is_kind[PORT], no0), n.both(h.is_kind[MIRROR], second),
             n.all({h.is_kind[STAGE], no0, numbered, n.either(n.inv(f1), empty)}), n.all({h.is_kind[MSTAGE], second, numbered, n.either(no0, empty)})};
  const int bad = n.both(x.valid, n.inv(n.any(right)));
  const int stop = n.both(h.running, n.any({h.alarm, n.is(s.at("since"), LIMIT), bad}));
  h.dec = n.inv(n.either(stop, n.both(h.end, n.inv(n.both(x.walk, x.walk2)))));
  return h;
}
struct Orders { int save, restore, img; };
static State follow(Net &n, const Half &h, const Pins &x, const V &judge, Orders &o) {
  n.g = G_NEXT;
  const State &s = h.s; State r = s;
  const V &out = s.at("out");
  int go;
  if (judge.size() == 1) go = judge[0];
  else {
    V fine; for (int c = 0; c < 3; c++) fine.push_back(n.either(judge[c], out[c]));
    go = n.all(fine);
    const int nobody = n.both(h.act, n.inv(n.any(out)));
    static const char *D[] = {"dis0", "dis1", "dis2"};
    for (int c = 0; c < 3; c++) {
      const int alone = n.all({nobody, n.inv(judge[c]), judge[(c + 1) % 3], judge[(c + 2) % 3]});
      const V &d = s.at(D[c]);
      r["out"][c] = n.either(out[c], n.both(alone, d[0]));
      r[D[c]] = n.mux(alone, n.inc(d), d);
    }
  }
  const int rs = n.both(h.act, n.inv(go)), on = n.both(h.act, go), pend = s.at("pend")[0], f0 = s.at("fin")[0], f1 = s.at("fin")[1];
  const int over = n.both(h.end, go), part = over, whole = n.both(over, n.is(s.at("stage"), STAGES - 1));
  const int run = n.both(h.running, go), waits = n.all({h.act, n.inv(pend), n.any(s.at("reset")), go});
  const int is_port = n.both(run, h.is_kind[PORT]), is_mirror = n.both(run, h.is_kind[MIRROR]), is_stage = n.both(run, h.is_kind[STAGE]);
  const int is_m = n.both(run, h.is_kind[MSTAGE]), walk = n.either(n.both(is_stage, f1), n.both(is_m, f0));
  const int fresh = n.either(rs, part), low = n.inv(s.at("tries")[1]), image = n.both(rs, n.inv(low));
  o = {part, rs, image};
  auto clear = [&](int c, const V &v) { V t; const int k = n.inv(c); for (int b : v) t.push_back(n.both(b, k)); return t; };
  r["stage"] = clear(image, n.mux(part, n.inc(s.at("stage")), s.at("stage")));
  r["fin"] = clear(fresh, {n.either(f0, is_stage), n.either(f1, is_m)});
  r["tries"] = clear(n.either(part, image), n.mux(n.both(rs, low), n.inc(s.at("tries")), s.at("tries")));
  const int full = n.is(s.at("attempts"), 15);
  r["attempts"] = n.mux(n.both(rs, n.inv(full)), n.inc(s.at("attempts")), s.at("attempts"));
  r["stopped"] = {n.either(s.at("stopped")[0], n.both(rs, full))};
  r["since"] = clear(fresh, n.mux(run, n.inc(s.at("since")), s.at("since")));
  r["reset"] = n.mux(fresh, n.num(RST, 3), n.mux(waits, n.dec(s.at("reset")), s.at("reset")));
  r["pend"] = clear(n.either(rs, over), {n.either(pend, walk)});
  r["round"] = clear(n.any({rs, walk}), n.mux(n.all({on, pend, n.inv(h.end)}), n.inc(s.at("round")), s.at("round")));
  r["done"] = {n.either(s.at("done")[0], whole)};
  const int alarm = n.all({rs, h.running, h.alarm}), path = n.inv(x.alert);
  const V &bl = s.at("blind"); const int un = n.all({rs, low, n.inv(alarm), n.inv(h.end)});
  r["blind"] = n.mux(un, n.inc(bl), bl); r["blind"][0] = n.both(r["blind"][0], n.inv(n.both(part, n.is(bl, 1))));
  const int sw0 = n.both(alarm, x.alert), sw1 = n.both(alarm, path);
  // A memory whose ring does not close for the second time in a row gives way to the spare one.
  const int lost = n.both(rs, h.end), g0 = n.both(lost, n.inv(x.walk)), g1 = n.both(lost, n.inv(x.walk2)), w0 = s.at("weak")[0], w1 = s.at("weak")[1];
  const int x0 = n.both(g0, w0), x1 = n.all({g1, w1, n.inv(x0)}), c0 = n.any({sw0, x0, n.both(un, n.either(n.is(bl, 1), n.is(bl, 4)))}), c1 = n.any({sw1, x1, n.both(un, n.either(n.is(bl, 2), n.is(bl, 6)))}), kp = n.inv(part);
  r["arr0"] = n.mux(c0, s.at("spare"), s.at("arr0")); r["arr1"] = n.mux(c1, s.at("spare"), s.at("arr1"));
  r["spare"] = n.mux(c0, s.at("arr0"), n.mux(c1, s.at("arr1"), s.at("spare")));
  r["weak"] = {n.all({kp, n.inv(c0), n.either(w0, g0)}), n.all({kp, n.inv(c1), n.either(w1, g1)})};
  // The signature of the values that have come from the first path and not yet from the twin.
  const int comes = n.either(is_port, is_mirror), kr = n.inv(rs); const V &count = s.at("count"); V value;
  for (int b = 0; b < 32; b++) value.push_back(n.both(comes, n.odd(x.data[b], is_mirror)));
  r["count"] = clear(rs, n.mux(is_port, n.inc(count), n.mux(is_mirror, n.dec(count), count)));
  const V far = scale(n, value, x.idx);
  for (int b = 0; b < 32; b++) { r["sum0"][b] = n.both(kr, n.odd(s.at("sum0")[b], value[b])); r["sum1"][b] = n.both(kr, n.odd(s.at("sum1")[b], far[b])); }
  for (int b = 0; b < IB; b++) r["sum2"][b] = n.both(kr, n.odd(s.at("sum2")[b], n.both(comes, x.idx[b])));
  return r;
}
struct Seen { State s; Orders o; int fits = -1, agree = -1; };  // what one copy shows; design 6: can it be trusted
// The parity bit that covers a register bit. Up to design 6 an agreed value and the output it becomes had the same
// one: a single gate wrong in the cycle that hands them over changed both, and the copy still fitted. In 7 they are apart.
static int column(int i, int design) { return (i + (design >= 7 ? 5 * (i / 64) : 0)) % 64; }
struct TestPins { V who, who2, fresh[2], load, side[2], row[2], parity[2], judge, expect, fit, orders, check;
  V force[2], refresh[2], quiet, mission, flags, sum, begin;
  V word() const { V r; for (const V *x : {&who, &who2, &fresh[0], &fresh[1], &load, &side[0], &side[1], &row[0], &row[1], &parity[0], &parity[1], &judge, &expect, &fit, &orders, &check, &force[0], &force[1], &refresh[0], &refresh[1], &quiet, &mission, &flags, &sum}) r.insert(r.end(), x->begin(), x->end()); return r; } };  // design 8 only; flags: complain, trusted (3), last step
struct Step { V first, second; bool complain = false; std::array<int, 3> trusted = {1, 1, 1}; };  // trusted: which copies must say "believe me"
//  // wires at 1: of the test, of the mission inputs; complaint expected
enum { SIDE = 29 };
struct Arbiter {
  std::vector<TestPins> tp; std::vector<Step> plan[3]; V complaint, observed[3]; std::vector<char> is_test;
  Net n; int design, copies; std::vector<Pins> pins; std::vector<Seen> seen; std::vector<V> regs;
  std::vector<V> nodes;  // of each copy, in the order in which they were made: the same place is the same gate
  // Design 8: registers of the control, their voted values, which spare, test running; rom[c][step]: wires at 1.
  struct Twin { V one, two, flip, turned; int any, quiet, well, lo, hi, still, over; V from[3]; int fit[2][3], differ[2][3], begin[2][3], end[2][3]; } twin[3];  // 8: the two computations, and the gates that compare them
  V sent[3], lane[3]; int votes[3][2] = {}; std::map<int, int> place_of;  // for prova.cpp: registers and decisions of a copy as the others see them
  V ctl[3], state[3], unit[3], active; std::vector<char> hard; std::vector<V> rom[3];
  explicit Arbiter(int design) : design(design), copies(design == 1 ? 1 : 3) {
    const V init = first_values(); const int bits = init.size(), par = design >= 4 ? 64 : 0;
    V sums(64, 0); sums[0] = design >= 7; for (int i = 0; i < bits; i++) sums[column(i, design)] ^= init[i];  // one bit the other way round: a copy full of zeros must not fit
    for (int c = 0; c < copies; c++) {
      n.now = c; n.g = G_IN; Pins p;
      auto pin = [&] { return n.add(PIN, 0, 0); };
      p.alert = pin(); p.valid = pin(); p.walk = pin();
      for (int i = 0; i < 3; i++) p.kind.push_back(pin());
      for (int i = 0; i < IB; i++) p.idx.push_back(pin());
      for (int i = 0; i < 32; i++) p.data.push_back(pin());
      p.walk2 = pin(); p.alert2 = pin();
      pins.push_back(p);
      n.g = G_REG; V r;
      for (int i = 0; i < bits + par; i++) { r.push_back(n.add(REG, 0, 0)); n.regs.push_back(r.back()); n.init.push_back(design == 8 ? i == bits + 1 : i < bits ? init[i] : sums[i - bits]); }  // 8: a reset leaves a copy that does not fit (two columns wrong), not an old state that does
      regs.push_back(r);
    }
    // Design 8: what leaves a copy goes through the switch of its place, which is not replaced with it.
    std::vector<std::pair<int, int>> later; int begin[3], broken[3]; V lanes[3][3], who8[3][2], voted[3][2]; std::vector<Pins> eff = pins;
    auto out = [&](int c, int x) {
      if (design != 8 || x < 2) return x;
      const int now = n.now, g = n.g; n.now = c + 8; n.g = G_SWITCH;
      const int r = n.either(n.either(n.both(x, unit[c][0]), n.both(x, unit[c][1])), n.both(x, unit[c][2]));
      n.now = now; n.g = g; return r;
    };
    enum { ACTIVE = 0, COPY = 1, STEP = 3, GAP = 16, AGAIN = 17, ODD = 18, LIAR = 24, STRANGE = 27, SUSPECT = 30, FRESH = 33, BAD = 36, MEMORY = 38, CTL = 39 };
    if (design == 8) {
      for (int c = 0; c < 3; c++) {
        n.now = c; n.g = G_CTRL; begin[c] = n.add(PIN, 0, 0);
        for (int i = 0; i < CTL; i++) { ctl[c].push_back(n.add(REG, 0, 0)); n.regs.push_back(ctl[c].back()); n.init.push_back(0); }
        n.g = G_SWITCH;
        for (int l = 0; l < 3; l++) { n.now = c + 8 + 4 * l; for (int i = 0; i < 2; i++) { lanes[c][l].push_back(n.add(REG, 0, 0)); n.regs.push_back(lanes[c][l].back()); n.init.push_back(0); } }
        n.now = c + 8;
        const int u0 = n.maj(lanes[c][0][0], lanes[c][1][0], lanes[c][2][0]), u1 = n.maj(lanes[c][0][1], lanes[c][1][1], lanes[c][2][1]);
        unit[c] = {n.both(n.inv(u0), n.inv(u1)), n.both(u0, n.inv(u1)), u1};
      }
      for (int c = 0; c < 3; c++) {
        n.now = c; n.g = G_CTRL; const int j[2] = {(c + 1) % 3, (c + 2) % 3};
        for (int i = 0; i < CTL; i++) state[c].push_back(n.maj(ctl[c][i], out(j[0], ctl[j[0]][i]), out(j[1], ctl[j[1]][i])));
        for (int rail = 0; rail < 2; rail++) {
          n.now = c + 4 * rail; const int run = n.both(state[c][ACTIVE], n.inv(state[c][GAP]));
          for (int z = 0; z < 3; z++) who8[c][rail].push_back(n.both(run, n.is({state[c][COPY], state[c][COPY + 1]}, z)));
          who8[c][rail].push_back(n.either(begin[c], n.both(state[c][ACTIVE], state[c][GAP])));  // all stand still, from the request to the end
          for (int z = 0; z < 3; z++) who8[c][rail].push_back(state[c][FRESH + z]);
        }
        n.now = c; active.push_back(out(c, state[c][ACTIVE]));
      }
      // Who is under test is voted once more: one control that is wrong can neither start a test nor prevent it.
      for (int c = 0; c < 3; c++) for (int rail = 0; rail < 2; rail++) {
        n.now = c + 4 * rail; n.g = G_CTRL; const int x = (c + 1) % 3, y = (c + 2) % 3;
        for (int z = 0; z < 7; z++) voted[c][rail].push_back(n.maj(who8[c][rail][z], out(x, who8[x][rail][z]), out(y, who8[y][rail][z])));
      }
    }
    std::vector<V> view[3], raw(3); V testing(3, 0), testing2(3, 0), holds[2] = {V(3, 0), V(3, 0)}; std::vector<V> nows[2];
    if (design >= 7) {
      n.g = G_TEST;
      for (int c = 0; c < 3; c++) {
        n.now = c; TestPins p; auto some = [&](int k) { V r; while (k--) r.push_back(n.add(PIN, 0, 0)); return r; };
        if (design == 7) { p.who = some(3); p.who2 = some(3); p.fresh[0] = some(3); p.fresh[1] = some(3); }
        else {
          for (int q = 0; q < 2; q++) p.force[q] = some(3), p.refresh[q] = some(3);
          p.quiet = some(2); p.mission = some(MISSION); p.flags = some(5); p.sum = some(1); p.begin = {begin[c]}; p.who = V(voted[c][0].begin(), voted[c][0].begin() + 3); p.who2 = V(voted[c][1].begin(), voted[c][1].begin() + 3);
          p.who[c] = n.both(p.who[c], n.inv(p.quiet[0])); n.now = c + 4; p.who2[c] = n.both(p.who2[c], n.inv(p.quiet[1])); n.now = c;
        }
        p.load =some(1 + bits + par); for (int j = 0; j < 2; j++) { p.side[j] = some(SIDE); p.row[j] = some((bits + SIDE - 1) / SIDE); p.parity[j] = some(64); }
        p.judge = some(4); p.expect = some(64); p.fit = some(1); p.orders = some(6); p.check = some(2); tp.push_back(p);
      }
      for (int c = 0; c < 3; c++) {
        n.now = c; const int j[2] = {(c + 1) % 3, (c + 2) % 3};
        // What a pattern orders counts only for a copy under test; its neighbours see the order of the control alone.
        auto told = [&](int rail, int all, V &who) { for (int z = 0; z < 3; z++) { if (z != c) who[z] = n.either(who[z], n.both(all, tp[c].force[rail][z])); tp[c].fresh[rail].push_back(n.either(voted[c][rail][4 + z], n.both(all, tp[c].refresh[rail][z]))); } };
        auto agreed = [&](int rail) { return design == 8 ? (rail ? tp[c].who2[c] : tp[c].who[c]) : rail ? n.all({tp[c].who2[c], tp[j[0]].who2[c], tp[j[1]].who2[c]}) : n.all({tp[c].who[c], tp[j[0]].who[c], tp[j[1]].who[c]}); };
        testing[c] = agreed(0);  // nobody leaves service alone
        if (design == 8) told(0, testing[c], tp[c].who);
        holds[0][c] = n.either(tp[c].who[j[0]], tp[c].who[j[1]]);
        n.now = c + 4; testing2[c] = agreed(1); if (design == 8) told(1, testing2[c], tp[c].who2); holds[1][c] = n.either(tp[c].who2[j[0]], tp[c].who2[j[1]]); if (design == 8) holds[1][c] = n.either(holds[1][c], voted[c][1][3]); n.now = c;  // each computation has its own order to hold
        if (design == 8) holds[0][c] = n.either(holds[0][c], voted[c][0][3]);
        if (design == 8) {  // under test the inputs of the work come from the patterns
          V in = pins[c].all();
          in = n.mux(testing[c], tp[c].mission, in); eff[c].alert = in[0]; eff[c].valid = in[1]; eff[c].walk = in[2];
          eff[c].kind.assign(in.begin() + 3, in.begin() + 6); eff[c].idx.assign(in.begin() + 6, in.begin() + 6 + IB); eff[c].data.assign(in.begin() + 6 + IB, in.begin() + 38 + IB); eff[c].walk2 = in[38 + IB]; eff[c].alert2 = in[39 + IB];
        }
        view[c].assign(3, regs[c]);
        for (int q = 0; q < 2; q++) for (int i = 0; i < bits + 64; i++) {
          const int flip = i < bits ? n.both(tp[c].side[q][i % SIDE], tp[c].row[q][i / SIDE]) : tp[c].parity[q][i - bits];
          if (!q && i < bits) twin[c].flip.push_back(flip);
          view[c][j[q]][i] = n.mux(testing[c], n.odd(regs[c][i], flip), out(j[q], regs[j[q]][i]));
        }
      }
    }
    V shared; std::vector<V> second(copies); std::vector<Orders> orders2(copies); std::vector<int> own(copies, -1);
    n.d.assign(n.regs.size(), 0);
    std::vector<Half> halves[2]; std::vector<V> scraps(2, V(copies, 0));
    // First both computations decide, then each uses the decisions of both: a judge says yes only if its
    // two computations do. Were they kept apart, one gate stuck at "no" would split all three copies for ever.
    for (int rail = design >= 6 ? 1 : 0; rail >= 0; rail--) {
    std::vector<V> now(copies); std::vector<int> &scrap = scraps[rail];
    for (int c = 0; c < copies; c++) {
      n.now = design == 2 ? 3 : c + 4 * rail; n.g = G_VOTE;
      if (design == 1) { now[0] = regs[0]; break; }
      if (design <= 3) { if (design == 3 || !c) for (int i = 0; i < bits; i++) now[c].push_back(n.maj(regs[0][i], regs[1][i], regs[2][i])); else now[c] = now[0]; continue; }
      const std::vector<V> &from = design >= 7 ? view[c] : regs;
      n.g = G_PAR; int fit[3], differ[3];
      for (int k = 0; k < 3; k++) {
        V col[64], fine;
        for (int i = 0; i < bits + 64; i++) col[i < bits ? column(i, design) : i - bits].push_back(from[k][i]);
        for (auto &v : col) fine.push_back(design >= 7 && &v == col ? n.tree(XOR, v, 0) : n.inv(n.tree(XOR, v, 0)));
        fit[k] = n.all(fine);
      }
      n.g = G_VOTE;
      for (int k = 0; k < 3; k++) {
        const int begin = n.op.size(); V t; for (int i = 0; i < bits; i++) t.push_back(n.odd(from[k][i], from[(k + 1) % 3][i])); differ[k] = n.any(t);
        Twin &w = twin[c]; w.from[k] = from[k]; w.fit[rail][k] = fit[k]; w.differ[rail][k] = differ[k]; w.begin[rail][k] = begin; w.end[rail][k] = n.op.size();
      }
      own[c] = fit[c]; if (!rail) raw[c] = {fit[0], fit[1], fit[2]};
      if (design >= 7) for (int k = 0; k < 3; k++) if (k != c) fit[k] = n.both(fit[k], n.inv(rail ? tp[c].who2[k] : tp[c].who[k]));  // a copy under test has no vote
      const int every = n.all({fit[0], fit[1], fit[2]});
      for (int i = 0; i < bits; i++) {
        V t; for (int k = 0; k < 3; k++) t.push_back(n.both(fit[k], from[k][i]));
        now[c].push_back(n.mux(every, n.maj(from[0][i], from[1][i], from[2][i]), n.any(t)));
      }
      V two; for (int k = 0; k < 3; k++) two.push_back(n.all({fit[k], fit[(k + 1) % 3], differ[k]}));
      scrap[c] = n.either(n.inv(n.any({fit[0], fit[1], fit[2]})), n.both(n.inv(every), n.any(two)));
    }
    for (int c = 0; c < copies; c++) { n.now = c + 4 * rail; halves[rail].push_back(decide(n, split(now[c]), eff[c])); }
    nows[rail] = now;
    if (design == 2) shared = now[0];
    }
    for (int rail = design >= 6 ? 1 : 0; rail >= 0; rail--) {
    std::vector<Half> &half = halves[rail]; std::vector<int> &scrap = scraps[rail];
    for (int c = 0; c < copies; c++) {
      n.now = c + 4 * rail; n.g = G_DEC; V judge;
      if (design >= 7) judge.assign(3, 0);
      if (design >= 7) for (int z = 0; z < 3; z++) {
        const int k = (c + z) % 3, q = (k + 5 - c) % 3; int yes[2]; for (int e = 0; e < 2; e++) yes[e] = k == c ? halves[e][k].dec : n.mux(rail ? testing2[c] : testing[c], tp[c].judge[2 * q + e], out(k, halves[e][k].dec));
        judge[k] = n.both(yes[0], yes[1]);
      } else for (int k = 0; k < copies; k++) judge.push_back(design >= 6 ? n.both(halves[0][k].dec, halves[1][k].dec) : half[k].dec);
      Seen v; v.s = split(design == 2 ? shared : V(regs[c].begin(), regs[c].begin() + bits));
      V d = join(follow(n, half[c], eff[c], judge, v.o));
      if (design >= 7) { const V &hold = holds[rail]; const int k = n.inv(hold[c]); d = n.mux(hold[c], nows[rail][c], d); v.o = {n.both(v.o.save, k), n.both(v.o.restore, k), n.both(v.o.img, k)};
        // A new copy is a new judge: the exclusion of the one it replaces must not last.
        State x = split(d); static const char *D[] = {"dis0", "dis1", "dis2"};
        for (int z = 0; z < 3; z++) { const int w = (c + z) % 3, old = n.inv(tp[c].fresh[rail][w]); x["out"][w] = n.both(x["out"][w], old); for (int &b : x[D[w]]) b = n.both(b, old); }
        d = join(x); }
      if (design >= 4) {
        int drop = scrap[c];  // 8: while all stand still nobody starts afresh: a single wire could do it, and the parity might not tell
        if (design == 8) { const V &w = voted[c][rail]; drop = n.both(drop, n.inv(n.any({w[3], w[(c + 1) % 3], w[(c + 2) % 3]}))); }
        const int k = n.inv(drop);
        for (int i = 0; i < bits; i++) d[i] = init[i] ? n.either(d[i], drop) : n.both(d[i], k);
        v.o.restore = n.either(v.o.restore, drop); v.o.img = n.either(v.o.img, drop); v.o.save = n.both(v.o.save, k);
        if (rail) { second[c] = d; orders2[c] = v.o; continue; }
        if (design >= 6) {
          n.g = G_DEC; v.fits = own[c];
          v.agree = n.inv(n.any({n.odd(v.o.save, orders2[c].save), n.odd(v.o.restore, orders2[c].restore), n.odd(v.o.img, orders2[c].img)}));
        }
        n.g = G_PAR; V col[64];
        for (int i = 0; i < bits; i++) col[column(i, design)].push_back(design >= 6 ? second[c][i] : d[i]);
        for (auto &t : col) d.push_back(design >= 7 && &t == col ? n.inv(n.tree(XOR, t, 0)) : n.tree(XOR, t, 0));
        if (design == 8) {
          // Look broken (all zeros but one parity bit: two columns wrong, so that one more wrong wire cannot make it fit) when the two computations differ in any bit: the parity alone could be deceived;
          // when all stand still and there is nobody to believe; at the end of its own test.
          const V &w = voted[c][1]; const int x = (c + 1) % 3, y = (c + 2) % 3; V t; Twin &tw = twin[c]; tw.one = V(d.begin(), d.begin() + bits); tw.two = second[c]; tw.quiet = n.inv(w[c]); tw.lo = n.op.size();
          for (int i = 0; i < bits; i++) { tw.flip[i] = n.both(tw.flip[i], w[c]); tw.turned.push_back(n.odd(second[c][i], tw.flip[i])); t.push_back(n.odd(d[i], tw.turned[i])); }  // under test, and only then, the patterns turn some bits: the comparison must notice
          t.push_back(n.odd(testing[c], testing2[c]));  // the copies that this one sees, and its inputs, depend on the first alone
          const int still = n.both(scraps[1][c], n.any({w[3], w[x], w[y]})), over = n.both(w[c], n.maj(tp[c].flags[4], out(x, tp[x].flags[4]), out(y, tp[y].flags[4])));
          t.push_back(n.inv(n.odd(n.inv(testing[c]), testing2[c])));  // the same for its opposite, which lets the others in
          broken[c] = n.any({n.both(tw.any = n.any(t), tw.quiet), still, over}); tw.hi = n.op.size(); tw.still = still; tw.over = over;
        }
      }
      if (design >= 7) {
        n.g = G_TEST; const int load = n.both(testing[c], tp[c].load[0]), k = n.inv(testing[c]);
        d = n.mux(load, V(tp[c].load.begin() + 1, tp[c].load.end()), d);
        if (design == 8) { const int well = n.inv(broken[c]); twin[c].well = well; for (int &b : d) b = n.both(b, well); d[bits + 1] = n.either(d[bits + 1], broken[c]); }
        observed[c] = {v.o.save, v.o.restore, v.o.img, v.agree, v.fits, n.odd(halves[0][c].dec, halves[1][c].dec)}; if (design == 8) observed[c][5] = n.odd(observed[c][5], twin[c].any);  // the last: a computation that wrongly says yes is hidden by the other
        const int mute = design == 8 ? n.inv(voted[c][0][c]) : k;  // 8: silent towards the world for the whole test, also when a pattern makes it act as in service
        v.fits = n.both(v.fits, mute); v.agree = n.both(v.agree, mute);
      }
      for (size_t i = 0; i < d.size(); i++) n.d[c * regs[0].size() + i] = d[i];
      if (design == 8) { v.fits = out(c, v.fits); v.agree = out(c, v.agree); v.o = {out(c, v.o.save), out(c, v.o.restore), out(c, v.o.img)}; for (auto &f : v.s) for (int &i : f.second) i = out(c, i); }
      seen.push_back(v);
    }
    }
    if (design >= 7) for (int c = 0; c < 3; c++) {  // the two in service compare the third with what is expected
      n.now = c; n.g = G_TEST; const int j[2] = {(c + 1) % 3, (c + 2) % 3}; const TestPins &p = tp[c]; V a, b;
      auto pick = [&](int x, int y) { return n.either(n.both(p.who[j[0]], x), n.both(p.who[j[1]], y)); };
      for (int i = 0; i < 64; i++) a.push_back(n.odd(pick(out(j[0], regs[j[0]][bits + i]), out(j[1], regs[j[1]][bits + i])), p.expect[i]));
      a.push_back(n.odd(pick(raw[c][j[0]], raw[c][j[1]]), p.fit[0]));
      for (int i = 0; i < 6; i++) b.push_back(n.odd(pick(out(j[0], observed[j[0]][i]), out(j[1], observed[j[1]][i])), p.orders[i]));
      complaint.push_back(n.either(n.both(p.check[0], n.any(a)), n.both(p.check[1], n.any(b))));
    }
    if (design == 8) {
      V command[3]; int good[3][2];
      // Each word of a pattern memory has an odd number of ones, counted twice. Both counts wrong: the memory is; that
      // pattern accuses nobody. Only one wrong: the copy that counts is broken.
      for (int c = 0; c < 3; c++) for (int rail = 0; rail < 2; rail++) { n.now = c + 4 * rail; n.g = G_CTRL; V w; for (int i : tp[c].word()) if (n.op[i] == PIN) w.push_back(i); good[c][rail] = n.tree(XOR, w, 0); }
      for (int c = 0; c < 3; c++) {  // the next state of the control, from the voted one
        n.now = c; n.g = G_CTRL; const V &s = state[c]; const TestPins &p = tp[c]; V d = s;
        const int on = s[ACTIVE], step = n.both(on, n.inv(s[GAP])), start = n.both(p.begin[0], n.inv(on)), x1 = (c + 1) % 3, x2 = (c + 2) % 3, last = n.both(step, n.maj(p.flags[4], out(x1, tp[x1].flags[4]), out(x2, tp[x2].flags[4])));
        const V copy = {s[COPY], s[COPY + 1]};
        const int over = n.both(on, s[GAP]), end = n.both(over, n.is(copy, 2)), clear = n.inv(n.either(end, start));
        V lost, uneven; for (int z = 0; z < 3; z++) { const int g0 = z == c ? good[z][0] : out(z, good[z][0]), g1 = z == c ? good[z][1] : out(z, good[z][1]); lost.push_back(n.both(n.inv(g0), n.inv(g1))); uneven.push_back(n.odd(g0, g1)); }
        const int bad = n.both(step, n.any(lost)), sure = n.inv(n.any({bad, s[BAD], s[BAD + 1]}));
        d[BAD] = bad; d[BAD + 1] = s[BAD]; d[MEMORY] = n.either(s[MEMORY], n.both(s[BAD + 1], n.inv(n.any({s[STRANGE], s[STRANGE + 1], s[STRANGE + 2]}))));  // a control at the wrong address is not a broken memory
        int odd[3][3];
        for (int z = 0, k = 0; z < 3; z++) for (int o = 0; o < 3; o++) if (o != z) {
          odd[z][o] = s[ODD + k];
          d[ODD + k] = n.both(clear, n.either(s[ODD + k], n.all({step, sure, n.is(copy, z), n.odd(o == c ? complaint[o] : out(o, complaint[o]), p.flags[0])}))); k++;
        }
        V blame, hit;
        for (int z = 0; z < 3; z++) {
          const int x = (z + 1) % 3, y = (z + 2) % 3;
          d[LIAR + z] = n.both(clear, n.either(s[LIAR + z], n.both(step, n.either(uneven[z], n.both(sure, n.either(n.odd(seen[z].fits, p.flags[1 + z]), n.odd(seen[z].agree, p.flags[1 + z])))))));
          V apart; for (int i = 0; i < CTL; i++) apart.push_back(n.odd(z == c ? ctl[z][i] : out(z, ctl[z][i]), s[i]));
          for (int rail = 0; rail < 2; rail++) for (int k = 0; k < 7; k++) apart.push_back(n.odd(z == c ? who8[z][rail][k] : out(z, who8[z][rail][k]), voted[c][rail][k]));
          d[STRANGE + z] = n.both(clear, n.either(s[STRANGE + z], n.both(on, n.any(apart))));  // its control is not where the others are
          blame.push_back(n.any({n.both(odd[z][x], odd[z][y]), n.both(odd[x][z], n.inv(odd[x][y])), n.both(odd[y][z], n.inv(odd[y][x])), s[LIAR + z], s[STRANGE + z]}));
        }
        const int again = n.all({end, n.any(blame), n.inv(s[AGAIN])}), close = n.both(end, n.inv(again));
        for (int z = 0; z < 3; z++) hit.push_back(n.all({blame[z], s[SUSPECT + z], s[AGAIN]}));
        const int some = n.both(close, n.inv(n.all(hit)));
        for (int z = 0; z < 3; z++) { d[SUSPECT + z] = n.mux(again, blame[z], s[SUSPECT + z]); command[c].push_back(n.both(some, hit[z])); d[FRESH + z] = command[c][z]; }
        d[ACTIVE] = n.either(start, n.both(on, n.inv(close))); d[AGAIN] = n.both(n.inv(start), n.either(again, n.both(s[AGAIN], n.inv(close))));
        d[GAP] = last; const V up = n.inc(copy); for (int i = 0; i < 2; i++) d[COPY + i] = n.both(clear, n.mux(over, up[i], copy[i]));
        const V number(s.begin() + STEP, s.begin() + GAP), more = n.inc(number); const int keep = n.inv(n.any({start, over, last}));
        for (int i = 0; i < GAP - STEP; i++) d[STEP + i] = n.both(keep, n.mux(step, more[i], number[i]));
        for (int i = 0; i < CTL; i++) later.push_back({ctl[c][i], d[i]});
      }
      for (int c = 0; c < 3; c++) for (int l = 0; l < 3; l++) {  // the choice of the spare: three registers, each voted again
        n.now = c + 8 + 4 * l; n.g = G_SWITCH; const int go = n.maj(out(0, command[0][c]), out(1, command[1][c]), out(2, command[2][c]));
        const int u0 = n.maj(lanes[c][0][0], lanes[c][1][0], lanes[c][2][0]), u1 = n.maj(lanes[c][0][1], lanes[c][1][1], lanes[c][2][1]);
        later.push_back({lanes[c][l][0], n.mux(go, n.both(n.inv(u0), n.inv(u1)), u0)}); later.push_back({lanes[c][l][1], n.either(u1, n.both(go, u0))});
      }
      for (int c = 0; c < 3; c++) for (auto &l : lanes[c]) lane[c].insert(lane[c].end(), l.begin(), l.end());
      std::map<int, int> place; for (size_t i = 0; i < n.regs.size(); i++) place[n.regs[i]] = i;
      for (auto &q : later) n.d[place[q.first]] = q.second;
    }
    for (size_t i = 0; i < n.regs.size(); i++) place_of[n.regs[i]] = i;
    if (design == 8) for (int c = 0; c < 3; c++) { for (int x : regs[c]) sent[c].push_back(out(c, x)); for (int e = 0; e < 2; e++) votes[c][e] = out(c, halves[e][c].dec); }  // gates that exist already
    hard.assign(n.op.size(), 0); for (size_t i = 0; i < n.op.size(); i++) hard[i] = n.op[i] == PIN || n.dom[i] >= 8;
    is_test.assign(n.op.size(), 0);
    for (auto &p : tp) for (int i : p.word()) is_test[i] = n.op[i] == PIN;
    if (design == 5) {
      n.now = 3; n.g = G_LAST; Seen v;
      auto m = [&](int x, int y, int z) { return n.maj(x, y, z); };
      for (auto &f : seen[0].s) for (size_t i = 0; i < f.second.size(); i++) v.s[f.first].push_back(m(f.second[i], seen[1].s[f.first][i], seen[2].s[f.first][i]));
      v.o = {m(seen[0].o.save, seen[1].o.save, seen[2].o.save), m(seen[0].o.restore, seen[1].o.restore, seen[2].o.restore), m(seen[0].o.img, seen[1].o.img, seen[2].o.img)};
      seen = {v};
    }
    // Gates that reach neither a register nor the outside are not built.
    std::vector<char> live(n.op.size(), 0); V todo = n.d; todo.insert(todo.end(), n.regs.begin(), n.regs.end()); todo.insert(todo.end(), complaint.begin(), complaint.end());
    static const char *SHOWN[] = {"stage", "fin", "reset", "pend", "done", "stopped", "arr0", "arr1"};
    for (auto &v : seen) { for (auto f : SHOWN) for (int i : v.s[f]) todo.push_back(i); todo.insert(todo.end(), {v.o.save, v.o.restore, v.o.img}); if (v.fits >= 0) todo.insert(todo.end(), {v.fits, v.agree}); }
    if (design == 8) {  // what must be known before the pattern memories can be read
      std::vector<char> done(n.op.size(), 0); V now;
      for (int c = 0; c < 3; c++) { now.insert(now.end(), unit[c].begin(), unit[c].end()); now.insert(now.end(), state[c].begin(), state[c].begin() + AGAIN + 1); now.push_back(active[c]); }
      todo.insert(todo.end(), now.begin(), now.end());
      while (!now.empty()) { int i = now.back(); now.pop_back(); if (done[i]) continue; done[i] = 1; if (n.op[i] <= XOR) { now.push_back(n.a[i]); if (n.op[i] != NOT) now.push_back(n.b[i]); } }
      for (size_t i = 2; i < n.op.size(); i++) if (done[i] && n.op[i] <= XOR) { first.push_back(i); packed_first.push_back({int(i), n.a[i], n.b[i], n.op[i]}); }
    }
    while (!todo.empty()) { int i = todo.back(); todo.pop_back(); if (live[i]) continue; live[i] = 1; if (n.op[i] <= XOR) { todo.push_back(n.a[i]); if (n.op[i] != NOT) todo.push_back(n.b[i]); } }
    std::vector<char> seen_first(n.op.size(), 0);
    for (auto &v : seen) { for (auto f : SHOWN) for (int i : v.s[f]) todo.push_back(i); if (v.fits >= 0) todo.push_back(v.fits); }
    while (!todo.empty()) { int i = todo.back(); todo.pop_back(); if (seen_first[i]) continue; seen_first[i] = 1; if (n.op[i] <= XOR) { todo.push_back(n.a[i]); if (n.op[i] != NOT) todo.push_back(n.b[i]); } }
    for (size_t i = 2; i < n.op.size(); i++) if (seen_first[i] && n.op[i] <= XOR) early.push_back(i);
    nodes.resize(4);
    for (size_t i = 2; i < n.op.size(); i++) if (live[i] || n.op[i] == PIN) { nodes[n.dom[i] % 4].push_back(i); if (n.op[i] <= XOR) order.push_back(i); }
    for (int i : order) packed.push_back({i, n.a[i], n.b[i], n.op[i]});
    for (int i : early) packed_early.push_back({i, n.a[i], n.b[i], n.op[i]});
  }
  // For the fast machine: which places of the order use a node, and the nodes that are not gates.
  std::vector<int> use_from, use_to; V sources;
  void fan() {
    if (!use_from.empty()) return;
    const size_t N = n.op.size(); std::vector<int> from(N + 1, 0); std::vector<char> gate(N, 0);
    for (int i : order) { gate[i] = 1; from[n.a[i] + 1]++; if (n.op[i] != NOT) from[n.b[i] + 1]++; }
    for (size_t i = 0; i < N; i++) from[i + 1] += from[i];
    use_to.resize(from[N]); std::vector<int> at(from);
    for (size_t k = 0; k < order.size(); k++) { const int i = order[k]; use_to[at[n.a[i]]++] = k; if (n.op[i] != NOT) use_to[at[n.b[i]]++] = k; }
    for (size_t i = 2; i < N; i++) if (!gate[i] && from[i + 1] > from[i]) sources.push_back(i);
    use_from = from;
  }
  struct Packed { int out, a, b, op; }; std::vector<Packed> packed, packed_early, packed_first;
  V order, early, first;  // all gates, and those that the world sees before the clock
};

// ---- processors, memories and receiver: one lane is one run ------------------------------------------------
enum { FINE, WRONG_A, WRONG_B, OPEN, ALERT, BROKEN_CPU, BROKEN_CELL, SCENES };
static const char *SCENE[] = {"nothing else wrong", "first path sends a wrong value", "twin sends a wrong value", "a wrong bit in a memory", "one alert", "one processor broken", "one memory broken"};
// Design 8 also: 6 the clock of the place misses one edge, 7 stops, 8 its reset comes for one cycle, 9 for good, 10 one
// edge too many; 16-20 the same for a block of 64 registers of a copy; 11 a wrong bit in the pattern memory, at step cycle.
struct Outer { int kind = 0, cycle = 0, a = 0, b = 0, c = 0, d = 0; };  // a fault in what is around the arbiter
struct Fault { int node = -1, cycle = 0, how = 0, unit = 0; };  // unit: which of the three circuits of the place; 0 the first.  // how: 0 inverted for one cycle, 2 stuck at 0, 3 stuck at 1
struct Run { Outer o, p; Fault f[3]; int scene = 0, stage = 0, test = 0; bool only = false; };  // test: bit 0 at the start, bit k after stage k; only: stop at the first complaint
struct Result { int end = 0, cycles = 0; bool wrong = false, noticed = false; int replaced = 0, needless = 0, found = -1, total = 0, repeated = 0, memory = 0; };  // end: 1 done, 2 stopped, 3 never ends, 4 only tested
static uint32_t gold(int i) { uint32_t v = 0x9E3779B9u * (i + 1); return v ^ v >> 15; }
// The values wait here, outside the arbiter: a bank for each path, each cell with check bits. An order to save moves what
// waits to the outputs; an order to restore forgets it. The receiver reads both banks: a cell whose check bits do not fit is
// left out, two good cells must say the same. Faults: kind 5 flips bit c of cell b, of bank a % 2, waiting (a < 2) or given; 6 the same bit stuck at d.
struct Shelf {
  struct Cell { uint32_t v = 0; uint64_t bad = 0; bool has = false; } cell[4][OUT]; bool hit = false;
  void put(int bank, int i, uint32_t v) { cell[bank][i] = {v, 0, true}; }
  void save() { for (int p = 0; p < 2; p++) for (int i = 0; i < OUT; i++) { Cell &w = cell[p][i]; if (w.has) cell[2 + p][i] = w; w = Cell(); } }
  void forget() { for (int p = 0; p < 2; p++) for (Cell &w : cell[p]) w = Cell(); }
  void fault(const Outer &o, int now) { if (o.kind == 5 && !hit && now >= o.cycle) { hit = true; cell[o.a][o.b].bad ^= 1ull << o.c; } }
  bool sound(const Outer &o, int now, int bank, int i) const { const Cell &w = cell[bank][i]; if (w.bad) return false; return !(o.kind == 6 && now >= o.cycle && o.a % 2 == bank % 2 && o.b == i && (o.c >= 32 || int(w.v >> o.c & 1) != o.d)); }  // stuck: the waiting cell and the given one are read through the same place
  int read(const Outer &o, int now, int i, uint32_t right) const {  // 0 nothing, 1 the right value, 2 a wrong one
    const Cell &a = cell[2][i], &b = cell[3][i]; const bool ga = sound(o, now, 2, i), gb = sound(o, now, 3, i);
    if (ga && gb && (a.has != b.has || (a.has && a.v != ~b.v))) return 0;
    if (ga && a.has) return a.v == right ? 1 : 2; if (gb && b.has) return ~b.v == right ? 1 : 2; return 0;
  }
};
struct World {
  int prog[2] = {0, 0}, back[2] = {0, 0}, t[2] = {0, 0}, exc = 0; bool used = false, open = false, lost[2] = {false, false}, back_lost[2] = {false, false}, take = true;
  int arr[2] = {0, 1}, rotten = -1;  // rotten: a memory with a broken cell
  bool dirty() const { return open || (rotten >= 0 && (arr[0] == rotten || arr[1] == rotten)); }
  In next(const Run &r, bool run, int fin, int now_exc, const int now_arr[2], bool walking) {
    In x;
    if (take) { arr[0] = now_arr[0]; arr[1] = now_arr[1]; take = false; }
    for (int p = 0; p < 2; p++) if (arr[p] != now_arr[p]) { lost[p] = true; arr[p] = now_arr[p]; }
    if (arr[0] == arr[1] || arr[0] == 3 || arr[1] == 3) lost[0] = lost[1] = true;
    if (r.scene == OPEN && walking && !used && prog[0] >= r.stage) { used = true; open = true; }
    if (r.scene == BROKEN_CELL && walking && rotten < 0 && prog[0] >= r.stage) rotten = r.stage % 2;
    x.walk = !(open || lost[0] || (rotten >= 0 && arr[0] == rotten)); x.walk2 = !(lost[1] || (rotten >= 0 && arr[1] == rotten));
    if (now_exc != exc) t[0] = t[1] = 0;
    exc = now_exc;
    for (int p = 0; p < 2; p++) {
      if (!run || (fin >> p & 1) || (p && exc && !(fin & 1))) { t[p] = 0; continue; }
      const int s = prog[p], cpu = exc & 1 ? 1 : exc & 2 ? 0 : p, now = ++t[p], shift = p ? (s & 1 ? -1 : 2) : 0;
      bool alert = false;
      if (r.scene == ALERT && !used && p == r.stage % 2 && s == r.stage && now == 7) used = alert = true;
      if (r.scene == BROKEN_CPU && cpu == r.stage % 2 && now == 13) alert = true;
      if (alert) { (p ? x.alert2 : x.alert) = 1; continue; }
      if (s >= STAGES) continue;
      if (now == 10 + shift || now == 14 + shift) {
        x.valid = 1; x.kind = p ? MIRROR : PORT; x.idx = 2 * s + (now == 14 + shift);
        uint32_t v = gold(x.idx);
        if (lost[p]) v ^= 0x10001;
        if (!used && s == r.stage && r.scene == (p ? WRONG_B : WRONG_A)) { used = true; v ^= 1u << (7 * r.stage + 3) % 32; }
        x.data = p ? ~v : v;
      }
      if (now == 20 + shift) { x.valid = 1; x.kind = p ? MSTAGE : STAGE; x.data = p ? ~(s + 1) : s + 1; prog[p]++; }
    }
    return x;
  }
  void orders(bool save, bool restore, bool img) {
    if (save) for (int p = 0; p < 2; p++) { back[p] = prog[p]; back_lost[p] = lost[p] || open; }
    if (restore) { for (int p = 0; p < 2; p++) { prog[p] = img ? 0 : back[p]; lost[p] = !img && back_lost[p]; if (img) { back[p] = 0; back_lost[p] = false; } } open = false; take = true; t[0] = t[1] = 0; }
  }
};
static const int LONGEST = 6000 + 16 * STAGES * WALK, SENT = 2 * STAGES < OUT ? 2 * STAGES : OUT;
struct Outside {  // processors and memories: first look at every lane, then act once for all
  virtual ~Outside() {}
  virtual void start(const Run *r, int lanes) = 0;
  virtual void look(int lane, bool run, int fin, int exc, const int arr[2], bool walking, int time) = 0;
  virtual void act(W open) = 0;
  virtual In give(int lane, int copy) = 0; virtual int given(int lane, int i) = 0; virtual void stage(int lane, int copy, int s) = 0;
  virtual void orders(int lane, bool save, bool restore, bool img) = 0;
  virtual uint32_t gold(int i) = 0;
  virtual int longest() = 0;
};
static std::function<Outside *()> outside_of;  // makes one for each thread

static uint32_t value(const std::vector<W> &v, const V &f, int from, int n) { uint32_t r = 0; for (int i = 0; i < n; i++) r |= uint32_t(v[f[from + i]] & 1) << i; return r; }
static bool trace = false, welcome = true;  // welcome: new copies become judges again
struct Machine {
  const Arbiter &m; std::vector<W> v, hold; std::vector<W> nx; std::unique_ptr<Outside> around;
  explicit Machine(const Arbiter &m) : m(m), v(m.n.op.size()), nx(m.n.regs.size()) { if (outside_of) around.reset(outside_of()); }
  void gates(int from, int to) { gates(m.packed, from, to); }
  void gates(const std::vector<Arbiter::Packed> &list, int from, int to) {
    const Arbiter::Packed *o = list.data(); W *x = v.data();
    static const W all = ~(W)0, A[4] = {0, all, all, 0}, X[4] = {all, 0, all, all}, N[4] = {all, 0, 0, 0};
    for (int k = from; k < to; k++) {
      const Arbiter::Packed &e = o[k]; const W p = x[e.a], q = x[e.b]; const int g = e.op; x[e.out] = (p & q & A[g]) ^ ((p ^ q) & X[g]) ^ N[g];  // no branches; the second input of NOT is 0
    }
  }
  struct Hit { int place, node, lane, cycle, how, unit = 0; };
  std::vector<W> dirty, before; bool whole = true;  // places to compute, last seen values of the sources, everything to compute
  template <class F> void sweep(const std::vector<Hit> &hits, F apply) {  // hits in order of place
    const size_t G = m.order.size(); W *x = v.data(); const Arbiter::Packed *o = m.packed.data(); const int *from = m.use_from.data(), *to = m.use_to.data();
    if (dirty.empty()) { dirty.assign(G / 64 + 1, 0); before.assign(m.sources.size(), 0); whole = true; }
    auto spread = [&](int node) { for (int k = from[node]; k < from[node + 1]; k++) dirty[to[k] >> 6] |= (W)1 << (to[k] & 63); };
    for (size_t i = 0; i < m.sources.size(); i++) { const int s = m.sources[i]; if (x[s] != before[i]) { before[i] = x[s]; if (!whole) spread(s); } }
    if (whole) { for (size_t k = 0; k < G; k++) dirty[k >> 6] |= (W)1 << (k & 63); }
    for (auto &h : hits) if (h.place >= 0) dirty[h.place >> 6] |= (W)1 << (h.place & 63);
    static const W all = ~(W)0, A[4] = {0, all, all, 0}, X[4] = {all, 0, all, all}, N[4] = {all, 0, 0, 0};
    size_t h = 0; while (h < hits.size() && hits[h].place < 0) h++;
    for (size_t w = 0; w < dirty.size(); w++) while (dirty[w]) {
      const int k = int(w * 64) + __builtin_ctzll(dirty[w]); dirty[w] &= dirty[w] - 1;
      const Arbiter::Packed &e = o[k]; const W p = x[e.a], q = x[e.b], old = x[e.out]; const int g = e.op;
      x[e.out] = (p & q & A[g]) ^ ((p ^ q) & X[g]) ^ N[g];
      while (h < hits.size() && hits[h].place < k) h++;
      for (; h < hits.size() && hits[h].place == k; h++) apply(hits[h]);
      if (x[e.out] != old && !whole) spread(e.out);
    }
    whole = false;
  }
  // Design 8: the self-test and the replacement happen in the gates; here only the world, the pattern memories,
  // the clocks, and the power: when a place chooses another circuit, that one starts with empty registers.
  void run8(const Run *r, int lanes, Result *res) {
    const Net &n = m.n; const W used = lanes == 64 ? ~(W)0 : ((W)1 << lanes) - 1; const int steps = m.rom[0].size() / 3;
    std::fill(v.begin(), v.end(), 0); v[1] = ~(W)0; for (size_t i = 0; i < n.regs.size(); i++) v[n.regs[i]] = n.init[i] ? ~(W)0 : 0;
    std::vector<Hit> hits, clocks;
    for (int l = 0; l < lanes; l++) for (auto &f : r[l].f) if (f.node >= 0) {
      auto p = std::lower_bound(m.order.begin(), m.order.end(), f.node); const bool gate = p != m.order.end() && *p == f.node;
      (f.how >= 6 && f.how != 11 ? clocks : hits).push_back({gate ? int(p - m.order.begin()) : -1, f.node, l, f.cycle, f.how, f.unit});
    }
    std::sort(hits.begin(), hits.end(), [](const Hit &x, const Hit &y) { return x.place < y.place; });
    struct Lane { bool want = false, on = false, redo = false; int saves = 0, paused = 0, now = 0, tests = 0, since = 0, unit[3] = {0, 0, 0}; } ts[64];
    for (int l = 0; l < lanes; l++) ts[l].want = r[l].test & 1;
    auto arrived = [&](const Hit &h, int clock) { const Lane &q = ts[h.lane]; return h.cycle < 100000 ? clock >= h.cycle : q.tests > h.cycle / 100000 || (q.tests == h.cycle / 100000 && clock - q.since >= h.cycle % 100000); };
    auto apply = [&](const Hit &h, int cycle) {
      if (h.how == 11 || !(m.hard[h.node] || ts[h.lane].unit[n.dom[h.node] % 4] == h.unit)) return;
      const W b = (W)1 << h.lane;
      if (h.how == 0) { if (h.cycle == cycle) v[h.node] ^= b; }
      else if (arrived(h, ts[h.lane].now)) { if (h.how == 3) v[h.node] |= b; else v[h.node] &= ~b; }
    };
    static const bool slow = getenv("SLOW"); whole = true;
    auto partly = [&](const std::vector<Arbiter::Packed> &list, const V &ids, int cycle) {
      if (!slow) { sweep(hits, [&](const Hit &h) { apply(h, cycle); }); return; }
      int from = 0;
      for (auto &h : hits) if (h.place >= 0) {
        const auto p = std::lower_bound(ids.begin(), ids.end(), h.node); if (p == ids.end() || *p != h.node) continue;
        const int to = p - ids.begin() + 1; gates(list, from, to); from = to; apply(h, cycle);
      }
      gates(list, from, ids.size());
    };
    // Power on: all registers at their reset value, no copy fits; one cycle with nothing asked and all three start from the first state.
    for (int l = 0; l < lanes; l++) ts[l].now = 0;
    for (auto &h : hits) if (h.place < 0) apply(h, -1);
    { int from = 0; if (!slow) sweep(hits, [&](const Hit &h) { apply(h, -1); }); else { for (auto &h : hits) if (h.place >= 0) { gates(from, h.place + 1); from = h.place + 1; apply(h, -1); } gates(from, m.order.size()); } for (size_t i = 0; i < n.regs.size(); i++) nx[i] = v[n.d[i]]; for (size_t i = 0; i < n.regs.size(); i++) v[n.regs[i]] = nx[i]; }
    const int longest = around ? around->longest() : LONGEST; if (around) around->start(r, lanes);
    World w[64]; W open = used; V cells; for (size_t i = 0; i < m.is_test.size(); i++) if (m.is_test[i]) cells.push_back(i);
    auto trust = [](W a, W b, W d, W ta, W tb, W td) -> W { // Three voices: the majority. Two: only what both say, because the switches come after the parity. One: that one.
      const W all = ta & tb & td, two = ~all & ((ta & tb) | (td & (ta | tb)));
      return (all & ((a & b) | (d & (a | b)))) | (two & (a | ~ta) & (b | ~tb) & (d | ~td)) | (~all & ~two & ((a & ta) | (b & tb) | (d & td))); };
    auto apart = [](W a, W b, W d, W ta, W tb, W td) -> W { return ~(ta & tb & td) & ((ta & tb & (a ^ b)) | (ta & td & (a ^ d)) | (tb & td & (b ^ d))); };
    auto fit = [&](int c) { return v[m.seen[c].fits]; };
    auto bit = [&](const char *f, int i) -> W { return trust(v[m.seen[0].s.at(f)[i]], v[m.seen[1].s.at(f)[i]], v[m.seen[2].s.at(f)[i]], fit(0), fit(1), fit(2)); };
    std::vector<Shelf> shelf(64); auto right = [&](int i) { return around ? around->gold(i) : gold(i); };
    auto weigh = [&](int l, bool all) { for (int i = 0; i < (around ? int(OUT) : SENT); i++) { const int k = around ? around->given(l, i) : shelf[l].read(r[l].o, ts[l].now, i, right(i)); if (k == 2 || (all && !k)) res[l].wrong = true; } };
    V mine[3]; for (size_t i = 0; i < n.regs.size(); i++) mine[n.dom[n.regs[i]] % 4].push_back(i);
    for (int cycle = 0; open; cycle++) {
      for (int l = 0; l < lanes; l++) ts[l].now = cycle - ts[l].paused;  // the time of the work, the same for the whole cycle
      for (auto &h : hits) if (h.place < 0 && n.op[h.node] == REG) apply(h, cycle);
      partly(m.packed_first, m.first, cycle);
      bool moved = false;
      for (int c = 0; c < 3; c++) {
        const W s0 = v[m.unit[c][0]], s1 = v[m.unit[c][1]], s2 = v[m.unit[c][2]];
        for (int l = 0; l < lanes; l++) if (open >> l & 1) {
          int &u = ts[l].unit[c]; const int now = s0 >> l & 1 ? 0 : s1 >> l & 1 ? 1 : s2 >> l & 1 ? 2 : u; if (now == u) continue;
          bool broken = false;
          for (auto &h : hits) if (h.lane == l && n.dom[h.node] % 4 == c && h.how && !m.hard[h.node] && h.unit == u && arrived(h, ts[l].now)) broken = true;
          for (auto &h : clocks) if (h.lane == l && n.dom[h.node] % 4 == c && h.how > 11 && h.unit == u) broken = true;
          res[l].replaced++; res[l].needless += !broken; u = now; moved = true;
          for (int i : mine[c]) if (!m.hard[n.regs[i]]) v[n.regs[i]] &= ~((W)1 << l);
          for (auto &h : hits) if (h.lane == l && h.place < 0 && n.op[h.node] == REG && h.how && n.dom[h.node] % 4 == c) apply(h, cycle);
        }
      }
      if (moved) partly(m.packed_first, m.first, cycle);
      // The pattern memories: each place reads its own, at the address that its own control gives.
      W any = 0; for (int c = 0; c < 3; c++) any |= v[m.state[c][0]] & open;
      for (int i : cells) v[i] = 0;
      if (any) for (int c = 0; c < 3; c++) {
        struct Group { int at; W lanes; }; std::vector<Group> groups; const V &s = m.state[c];
        for (W q = v[s[0]] & ~v[s[16]] & open; q; q &= q - 1) {
          const int l = __builtin_ctzll(q); int step = 0; for (int i = 0; i < 13; i++) step |= int(v[s[3 + i]] >> l & 1) << i;
          const int copy = int(v[s[1]] >> l & 1) | int(v[s[2]] >> l & 1) << 1; if (copy == 3 || step >= steps) continue;
          const int at = copy * steps + step; bool put = false; for (auto &g : groups) if (g.at == at) { g.lanes |= (W)1 << l; put = true; } if (!put) groups.push_back({at, (W)1 << l});
        }
        for (auto &g : groups) {
          for (int i : m.rom[c][g.at]) v[i] |= g.lanes;
          for (auto &h : hits) if (h.how == 11 && h.cycle == g.at && n.dom[h.node] % 4 == c && (g.lanes >> h.lane & 1)) v[h.node] ^= (W)1 << h.lane;
        }
      }
      W begin = 0; for (int l = 0; l < lanes; l++) if (ts[l].want) begin |= (W)1 << l;
      for (auto &p : m.tp) v[p.begin[0]] = begin;
      auto of_test = [&](int i) { return m.is_test[i] || i == m.tp[n.dom[i] % 4].begin[0]; };
      for (auto &h : hits) if (h.place < 0 && n.op[h.node] == PIN && of_test(h.node)) apply(h, cycle);
      partly(m.packed_early, m.early, cycle);
      const W a0 = v[m.active[0]], a1 = v[m.active[1]], a2 = v[m.active[2]], B = (a0 & a1) | (a2 & (a0 | a1));
      const W T = bit("fin", 0), T1 = bit("fin", 1), P = bit("pend", 0), D = bit("done", 0), X = bit("stopped", 0), R = bit("reset", 0) | bit("reset", 1) | bit("reset", 2) | ~(fit(0) | fit(1) | fit(2));
      const W E0 = 0, E1 = 0, A[4] = {bit("arr0", 0), bit("arr0", 1), bit("arr1", 0), bit("arr1", 1)}; W in3[3][MISSION] = {};
      const W g0 = v[m.state[0][17]], g1 = v[m.state[1][17]], g2 = v[m.state[2][17]], G = (g0 & g1) | (g2 & (g0 | g1)), M = (v[m.ctl[0][38]] & v[m.ctl[1][38]]) | (v[m.ctl[2][38]] & (v[m.ctl[0][38]] | v[m.ctl[1][38]]));
      auto put = [&](int l, const In &x, int copy) { W *in = in3[copy];
        const W b = (W)1 << l; if (x.alert) in[0] |= b; if (x.valid) in[1] |= b; if (x.walk) in[2] |= b;
        for (int i = 0; i < 3; i++) if (x.kind >> i & 1) in[3 + i] |= b;
        for (int i = 0; i < IB; i++) if (x.idx >> i & 1) in[6 + i] |= b;
        if (x.walk2) in[38 + IB] |= b;
        if (x.alert2) in[39 + IB] |= b;
        if (!around && !copy && x.valid && !x.alert && !x.alert2 && (x.kind == PORT || x.kind == MIRROR) && x.idx < OUT) shelf[l].put(x.kind == MIRROR, x.idx, x.data);
        for (uint32_t d = x.data; d; d &= d - 1) in[6 + IB + __builtin_ctz(d)] |= b; };
      for (int l = 0; l < lanes; l++) if (open >> l & 1) {
        const W b = (W)1 << l; Result &q = res[l]; Lane &t = ts[l]; const bool on = B & b;
        if (on) t.want = false; if (t.on && !on) { t.tests++; t.since = cycle - t.paused; } t.on = on;
        const bool busy = on || t.want, redo = G & b; if (redo && !t.redo) q.repeated++; t.redo = redo;
        shelf[l].fault(r[l].o, ts[l].now);
        const int end = D & b ? 1 : X & b ? 2 : cycle - t.paused >= longest || cycle >= 24 * steps + longest + 2000 ? 3 : 0;
        if (end == 1) { weigh(l, true); if (w[l].dirty()) q.wrong = true; }
        if (end > 1 || (end && !busy)) { open &= ~b; q.end = end; q.total = cycle; q.cycles = cycle - t.paused; q.noticed = q.replaced; continue; }
        if (M & b) q.memory = 1;
        if (busy) t.paused++;
        const int arr[2] = {int(A[0] >> l & 1) | int(A[1] >> l & 1) << 1, int(A[2] >> l & 1) | int(A[3] >> l & 1) << 1};
        if (around) { for (int c = 0; c < 3; c++) { int s = 0; for (int i = 0; i < 3; i++) s |= int(v[m.seen[c].s.at("stage")[i]] >> l & 1) << i; around->stage(l, c, s); } around->look(l, !busy && !((R | P) & b), int(T >> l & 1) | int(T1 >> l & 1) << 1, int(E0 >> l & 1) | int(E1 >> l & 1) << 1, arr, !busy && (P & b), cycle - t.paused); continue; }
        const In x = w[l].next(r[l], !busy && !((R | P) & b), int(T >> l & 1) | int(T1 >> l & 1) << 1, int(E0 >> l & 1) | int(E1 >> l & 1) << 1, arr, !busy && (P & b)); for (int c = 0; c < 3; c++) put(l, x, c);
      }
      if (around) { around->act(open); for (int l = 0; l < lanes; l++) if (open >> l & 1) for (int c = 0; c < 3; c++) put(l, around->give(l, c), c); }
      if (r[0].only) {  // one run told cycle by cycle, when something changes
        static std::string last; std::string now; static const int at[] = {0, 1, 2, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 38}; static const char *what[] = {"on", "copy1", "copy2", "again", "odd01", "odd02", "odd10", "odd12", "odd20", "odd21", "liar0", "liar1", "liar2", "strange0", "strange1", "strange2", "suspect0", "suspect1", "suspect2", "fresh0", "fresh1", "fresh2", "memory"};
        for (int i = 0; i < 23; i++) { const int s = (v[m.state[0][at[i]]] & 1) + (v[m.state[1][at[i]]] & 1) + (v[m.state[2][at[i]]] & 1); if (s) now += std::string(" ") + what[i] + (s == 3 ? "" : "*"); }
        now += " fits"; for (int c = 0; c < 3; c++) now += v[m.seen[c].fits] & 1 ? "1" : "0"; now += " units"; for (int c = 0; c < 3; c++) now += char(48 + ts[0].unit[c]);
        if (X & 1) now += " STOPPED"; if (R & 1) now += " reset"; if (P & 1) now += " pend";
        int step = 0; for (int i = 0; i < 13; i++) step |= int(v[m.state[(0)][3 + i]] & 1) << i;
        if (now != last) printf("cycle %d work %d step %d:%s\n", cycle, ts[0].now, step, now.c_str()); last = now;
      }
      if (!open) break;
      for (int c = 0; c < 3; c++) { const Pins &p = m.pins[c]; const W *in = in3[c]; v[p.alert] = in[0]; v[p.valid] = in[1]; v[p.walk] = in[2]; for (int i = 0; i < 3; i++) v[p.kind[i]] = in[3 + i]; for (int i = 0; i < IB; i++) v[p.idx[i]] = in[6 + i]; for (int i = 0; i < 32; i++) v[p.data[i]] = in[6 + IB + i]; v[p.walk2] = in[38 + IB]; v[p.alert2] = in[39 + IB]; }
      for (auto &h : hits) if (h.place < 0 && n.op[h.node] == PIN && !of_test(h.node)) apply(h, cycle);
      if (!slow) sweep(hits, [&](const Hit &h) { apply(h, cycle); });
      else { int from = 0; for (auto &h : hits) if (h.place >= 0) { gates(from, h.place + 1); from = h.place + 1; apply(h, cycle); } gates(from, m.order.size()); }
      auto vote = [&](auto pick) { return trust(v[pick(m.seen[0])], v[pick(m.seen[1])], v[pick(m.seen[2])], v[m.seen[0].agree], v[m.seen[1].agree], v[m.seen[2].agree]); };
      const W sv = vote([](const Seen &s) { return s.o.save; }), rs = vote([](const Seen &s) { return s.o.restore; }), im = vote([](const Seen &s) { return s.o.img; });
      for (W q = (sv | rs) & open; q; q &= q - 1) {
        const int l = __builtin_ctzll(q); if ((sv >> l & 1) && w[l].dirty()) res[l].wrong = true;
        if (sv >> l & 1) shelf[l].save(); if (rs >> l & 1) shelf[l].forget(); if (around) around->orders(l, sv >> l & 1, rs >> l & 1, im >> l & 1); if (sv >> l & 1) weigh(l, false);
        if (!around) w[l].orders(sv >> l & 1, rs >> l & 1, im >> l & 1);
        if ((sv >> l & 1) && !ts[l].on && !ts[l].want && (r[l].test >> ++ts[l].saves & 1)) ts[l].want = true;
      }
      for (size_t i = 0; i < n.regs.size(); i++) nx[i] = v[n.d[i]];
      // Clocks and resets, of a whole place or of one block of registers of the circuit in use.
      W twice = 0;
      auto reach = [&](const Hit &h, auto act) {
        const V &all = mine[n.dom[h.node] % 4]; int block = -1; if (h.how > 11) for (size_t k = 0; k < all.size(); k++) if (n.regs[all[k]] == h.node) block = k / 64;
        for (size_t k = 0; k < all.size(); k++) if (block < 0 || (int(k / 64) == block && !m.hard[n.regs[all[k]]])) act(all[k]);
      };
      for (auto &h : clocks) {
        const int how = h.how > 11 ? h.how - 10 : h.how; const W b = (W)1 << h.lane; if (!(open & b) || (h.how > 11 && ts[h.lane].unit[n.dom[h.node] % 4] != h.unit)) continue;
        if (how == 7 || how == 9 ? !arrived(h, cycle + 1 - ts[h.lane].paused) : h.cycle != cycle) continue;
        if (how == 10) { twice |= b; continue; }
        reach(h, [&](int i) { const W x = how <= 7 ? v[n.regs[i]] : n.init[i] ? ~(W)0 : 0; nx[i] = (nx[i] & ~b) | (x & b); });
      }
      for (size_t i = 0; i < n.regs.size(); i++) v[n.regs[i]] = nx[i];
      if (twice) {
        gates(0, m.order.size()); whole = true; std::vector<W> more; for (int i : n.d) more.push_back(v[i]);
        for (auto &h : clocks) if (h.how % 10 == 0 && h.cycle == cycle && (twice >> h.lane & 1)) { const W b = (W)1 << h.lane; reach(h, [&](int i) { v[n.regs[i]] = (v[n.regs[i]] & ~b) | (more[i] & b); }); }
      }
    }
  }
  struct Test { int copy = -1, step = 0, saves = 0, paused = 0; bool gap = false, odd[3][3] = {}, liar[3] = {}, again = false, suspect[3] = {}, fresh[3] = {}; int tests = 0, since = 0; };
  void run(const Run *r, int lanes, Result *res) {
    const Net &n = m.n; const W used = lanes == 64 ? ~(W)0 : ((W)1 << lanes) - 1;
    std::fill(v.begin(), v.end(), 0); v[1] = ~(W)0;
    for (size_t i = 0; i < n.regs.size(); i++) v[n.regs[i]] = n.init[i] ? ~(W)0 : 0;
    std::vector<Hit> hits;
    for (int l = 0; l < lanes; l++) for (auto &f : r[l].f) if (f.node >= 0) {
      auto p = std::lower_bound(m.order.begin(), m.order.end(), f.node);
      const bool gate = p != m.order.end() && *p == f.node;
      hits.push_back({gate ? int(p - m.order.begin()) : -1, f.node, l, f.cycle, f.how});
    }
    std::sort(hits.begin(), hits.end(), [](const Hit &x, const Hit &y) { return x.place < y.place; });
    Test ts[64]; struct Now { int copy, step; W lanes; }; std::vector<Now> now; bool dirty = false;
    if (m.design == 7) for (int l = 0; l < lanes; l++) if (r[l].test & 1) ts[l].copy = 0;
    // A lasting fault at 100000 * k + n comes n cycles of work after the end of the k-th self-test.
    auto arrived = [&](const Hit &h, int clock) { const Test &q = ts[h.lane]; return h.cycle < 100000 ? clock >= h.cycle : q.tests > h.cycle / 100000 || (q.tests == h.cycle / 100000 && clock - q.since >= h.cycle % 100000); };
    auto apply = [&](const Hit &h, int cycle) {
      if (h.how) cycle -= ts[h.lane].paused;  // lasting faults come at a moment of the work, not of the test
      const W b = (W)1 << h.lane;
      if (h.how == 0) { if (h.cycle == cycle) v[h.node] ^= b; }
      else if (arrived(h, cycle)) { if (h.how == 3) v[h.node] |= b; else v[h.node] &= ~b; }
    };
    World w[64]; W open = used; std::vector<char> ended(64, 0); W odd = 0;
    const int S = m.seen.size();
    auto trust = [](W a, W b, W d, W ta, W tb, W td) -> W { const W all = ta & tb & td; return (all & ((a & b) | (d & (a | b)))) | (~all & ((a & ta) | (b & tb) | (d & td))); };
    const bool careful = m.design >= 6; auto ok = [&](int s) { return v[m.seen[s].fits]; }; auto sure = [&](int s) { return v[m.seen[s].agree]; };
    auto vote = [&](auto pick) -> W { if (careful) return trust(v[pick(m.seen[0])], v[pick(m.seen[1])], v[pick(m.seen[2])], sure(0), sure(1), sure(2)); if (S == 1) return v[pick(m.seen[0])]; const W a = v[pick(m.seen[0])], b = v[pick(m.seen[1])], c = v[pick(m.seen[2])]; return (a & b) | (c & (a | b)); };
    // Places of the outputs, looked up once.
    struct Out { V id[3]; };
    auto find = [&](const char *f) { Out o; for (int s = 0; s < S; s++) o.id[s] = m.seen[s].s.at(f); return o; };
    static thread_local std::map<const Arbiter *, std::map<std::string, Out>> cache;
    auto &c = cache[&m]; if (c.empty()) for (auto f : {"fin", "reset", "pend", "done", "stopped", "arr0", "arr1"}) c[f] = find(f);
    std::vector<Shelf> shelf(64); auto weigh = [&](int l, bool all) { for (int i = 0; i < SENT; i++) { const int k = shelf[l].read(r[l].o, 0, i, gold(i)); if (k == 2 || (all && !k)) res[l].wrong = true; } };
    auto bit = [&](const Out &o, int i) -> W { const W a = v[o.id[0][i]]; if (S == 1) return a; const W b = v[o.id[1][i]], d = v[o.id[2][i]]; if (careful) return trust(a, b, d, ok(0), ok(1), ok(2)); return (a & b) | (d & (a | b)); };
    const Out &fin = c["fin"], &rst = c["reset"], &pend = c["pend"], &done = c["done"], &stopped = c["stopped"], &a0 = c["arr0"], &a1 = c["arr1"];
    for (int cycle = 0; open; cycle++) {
      size_t h = 0;
      for (; h < hits.size() && hits[h].place < 0; h++) if (n.op[hits[h].node] == REG) apply(hits[h], cycle);
      if (m.design == 7) {
        now.clear();
        for (int l = 0; l < lanes; l++) if ((open >> l & 1) && ts[l].copy >= 0 && !ts[l].gap) {
          bool put = false; for (auto &q : now) if (q.copy == ts[l].copy && q.step == ts[l].step) { q.lanes |= (W)1 << l; put = true; }
          if (!put) now.push_back({ts[l].copy, ts[l].step, (W)1 << l});
        }
        if (dirty || !now.empty() || !cycle || h) for (size_t i = 0; i < m.is_test.size(); i++) if (m.is_test[i]) v[i] = 0;
        dirty = !now.empty();
        for (auto &q : now) for (int i : m.plan[q.copy][q.step].first) v[i] |= q.lanes;
        for (int l = 0; l < lanes; l++) for (int c = 0; c < 3; c++) if (ts[l].fresh[c]) { ts[l].fresh[c] = false; dirty = true; if (welcome) for (auto &p : m.tp) for (auto &x : p.fresh) v[x[c]] |= (W)1 << l; }
        for (size_t k = 0; k < h; k++) if (m.is_test[hits[k].node]) apply(hits[k], cycle);
      }
      // What the world sees before the clock: registers, or the last voter, which needs its gates first.
      if (m.design == 2 || m.design >= 5) {  // shown values come from gates that depend on registers only
        int from = 0;
        for (size_t k = h; k < hits.size(); k++) {
          const auto p = std::lower_bound(m.early.begin(), m.early.end(), hits[k].node);
          if (p == m.early.end() || *p != hits[k].node) continue;
          const int to = p - m.early.begin() + 1; gates(m.packed_early, from, to); from = to; apply(hits[k], cycle);
        }
        gates(m.packed_early, from, m.early.size());
      }
      const W T = bit(fin, 0), T1 = bit(fin, 1), R = bit(rst, 0) | bit(rst, 1) | bit(rst, 2) | (careful ? ~(ok(0) | ok(1) | ok(2)) : 0), P = bit(pend, 0), D = bit(done, 0), X = bit(stopped, 0);
      if (m.copies == 3 && m.design < 7) for (size_t i = 0; i < m.regs[0].size(); i++) odd |= (v[m.regs[0][i]] ^ v[m.regs[1][i]]) | (v[m.regs[0][i]] ^ v[m.regs[2][i]]);
      W E0 = 0, E1 = 0, A[4] = {bit(a0, 0), bit(a0, 1), bit(a1, 0), bit(a1, 1)};
      W in[MISSION] = {};
      for (int l = 0; l < lanes; l++) {
        if (!(open >> l & 1)) continue;
        const W b = (W)1 << l; Result &q = res[l];
        if (D & b) { q.end = 1; q.cycles = cycle; weigh(l, true); if (w[l].dirty()) q.wrong = true; }
        else if (X & b) q.end = 2, q.cycles = cycle;
        else if (cycle - ts[l].paused >= LONGEST) q.end = 3, q.cycles = cycle;
        const bool busy = ts[l].copy >= 0;
        if (q.end) { open &= ~b; q.total = q.cycles; q.cycles -= ts[l].paused; q.noticed = m.design == 7 ? q.replaced > 0 : odd & b; continue; }
        const int arr[2] = {int(A[0] >> l & 1) | int(A[1] >> l & 1) << 1, int(A[2] >> l & 1) | int(A[3] >> l & 1) << 1};
        const In x = w[l].next(r[l], !busy && !((R | P) & b), int(T >> l & 1) | int(T1 >> l & 1) << 1, int(E0 >> l & 1) | int(E1 >> l & 1) << 1, arr, !busy && (P & b));
        if (x.alert) in[0] |= b;
        if (x.valid) in[1] |= b;
        if (x.walk) in[2] |= b;
        if (x.walk2) in[38 + IB] |= b;
        if (x.alert2) in[39 + IB] |= b;
        if (x.valid && !x.alert && !x.alert2 && (x.kind == PORT || x.kind == MIRROR) && x.idx < OUT) shelf[l].put(x.kind == MIRROR, x.idx, x.data);
        for (int i = 0; i < 3; i++) { if (x.kind >> i & 1) in[3 + i] |= b; } for (int i = 0; i < IB; i++) if (x.idx >> i & 1) in[6 + i] |= b;
        for (uint32_t d = x.data; d; d &= d - 1) in[6 + IB + __builtin_ctz(d)] |= b;
      }
      if (!open) break;
      for (auto &p : m.pins) {
        v[p.alert] = in[0]; v[p.valid] = in[1]; v[p.walk] = in[2];
        for (int i = 0; i < 3; i++) v[p.kind[i]] = in[3 + i];
        for (int i = 0; i < IB; i++) v[p.idx[i]] = in[6 + i];
        for (int i = 0; i < 32; i++) v[p.data[i]] = in[6 + IB + i];
        v[p.walk2] = in[38 + IB]; v[p.alert2] = in[39 + IB];
      }
      for (auto &q : now) {
        const Pins &p = m.pins[q.copy]; for (int i : {p.alert, p.valid, p.walk, p.walk2, p.alert2}) v[i] &= ~q.lanes;
        for (const V *x : {&p.kind, &p.idx, &p.data}) for (int i : *x) v[i] &= ~q.lanes;
        for (int i : m.plan[q.copy][q.step].second) v[i] |= q.lanes;
      }
      for (size_t k = 0; k < h; k++) if (n.op[hits[k].node] == PIN && !m.is_test[hits[k].node]) apply(hits[k], cycle);
      int from = 0;
      for (size_t k = h; k < hits.size(); k++) { gates(from, hits[k].place + 1); from = hits[k].place + 1; apply(hits[k], cycle); }
      gates(from, m.order.size());
      const W sv = vote([](const Seen &s) { return s.o.save; }), rs = vote([](const Seen &s) { return s.o.restore; }), im = vote([](const Seen &s) { return s.o.img; });
      if (trace && lanes == 1) {
        printf("%d test %d/%d |", cycle, ts[0].copy, ts[0].step);
        const int design = m.design; for (int k = 0; k < 3; k++) { const int B = m.regs[k].size() - 64; W p[64] = {}; for (int i = 0; i < B + 64; i++) p[i < B ? column(i, design) : i - B] ^= v[m.regs[k][i]]; bool fit = true; p[0] ^= design >= 7; for (W x : p) fit &= !(x & 1);
          printf(" copy %d fit %d stage %d reset %d save %d restore %d img %d fits %d agree %d |", k, fit, (int)(value(v, m.regs[k], 0, 3)), (int)value(v, m.regs[k], 19, 3), int(v[m.seen[k].o.save] & 1), int(v[m.seen[k].o.restore] & 1), int(v[m.seen[k].o.img] & 1), int(v[m.seen[k].fits] & 1), int(v[m.seen[k].agree] & 1)); }
        printf(" receiver: save %d restore %d wrong %d\n", int(sv & 1), int(rs & 1), res[0].wrong);
      }
      for (W q = (sv | rs) & open; q; q &= q - 1) {
        const int l = __builtin_ctzll(q);
        if (sv >> l & 1) shelf[l].save(); if (rs >> l & 1) shelf[l].forget(); if (sv >> l & 1) weigh(l, false);
        if ((sv >> l & 1) && w[l].dirty()) res[l].wrong = true;  // a memory that is known to be wrong was accepted
        w[l].orders(sv >> l & 1, rs >> l & 1, im >> l & 1);
        if (m.design == 7 && (sv >> l & 1) && ts[l].copy < 0 && (r[l].test >> ++ts[l].saves & 1)) { ts[l].copy = 0; ts[l].step = -1; }
      }
      for (auto &q : now) for (int c = 0; c < 3; c++) {  // what each copy says of itself to the receiver
        const W say = m.plan[q.copy][q.step].trusted[c] ? ~(W)0 : 0;
        for (W x = ((v[m.seen[c].fits] ^ say) | (v[m.seen[c].agree] ^ say)) & q.lanes; x; x &= x - 1) {
          const int l = __builtin_ctzll(x); ts[l].liar[c] = true; if (res[l].found < 0) res[l].found = q.copy * m.plan[0].size() + q.step;
          if (r[l].only) { res[l].end = 4; open &= ~((W)1 << l); }
        }
      }
      for (auto &q : now) for (int j = 1; j < 3; j++) {
        const int o = (q.copy + j) % 3;
        for (W x = (v[m.complaint[o]] ^ (m.plan[q.copy][q.step].complain ? ~(W)0 : 0)) & q.lanes; x; x &= x - 1) {
          const int l = __builtin_ctzll(x); ts[l].odd[q.copy][o] = true;
          if (res[l].found < 0) res[l].found = q.copy * m.plan[0].size() + q.step;
          if (r[l].only) { res[l].end = 4; open &= ~((W)1 << l); }
        }
      }
      for (size_t i = 0; i < n.regs.size(); i++) nx[i] = v[n.d[i]];
      for (size_t i = 0; i < n.regs.size(); i++) v[n.regs[i]] = nx[i];
      if (m.design == 7) for (int l = 0; l < lanes; l++) if ((open >> l & 1) && ts[l].copy >= 0) {
        Test &q = ts[l]; if (q.step >= 0) q.paused++;
        if (!q.gap) { if (++q.step == (int)m.plan[q.copy].size()) q.gap = true; continue; }
        q.gap = false; q.step = 0; if (++q.copy < 3) continue;
        // Both watchers complain: the copy is broken. Only one does: the watcher is. A broken copy gives way to a spare one.
        q.copy = -1; bool blame[3] = {}; int many = 0;
        for (int c = 0; c < 3; c++) { const int a = (c + 1) % 3, b = (c + 2) % 3; if (q.odd[c][a] && q.odd[c][b]) blame[c] = true; else if (q.odd[c][a]) blame[a] = true; else if (q.odd[c][b]) blame[b] = true; }
        for (int c = 0; c < 3; c++) { if (q.liar[c]) blame[c] = true; q.liar[c] = false; }
        for (auto &x : q.odd) for (bool &y : x) y = false;
        for (bool x : blame) many += x;
        if (many && !q.again && !r[l].only) {  // it may have been a passing fault: once more, from the first copy
          q.again = true; for (int c = 0; c < 3; c++) q.suspect[c] = blame[c]; q.copy = 0; res[l].repeated++; continue;
        }
        if (q.again) { many = 0; for (int c = 0; c < 3; c++) many += blame[c] = blame[c] && q.suspect[c]; q.again = false; }
        if (many < 3) for (int c = 0; c < 3; c++) if (blame[c]) {
          bool broken = false;
          for (auto &x : hits) if (x.lane == l && n.dom[x.node] % 4 == c && x.how && arrived(x, cycle + 1 - q.paused)) { broken = true; x.how = 0; x.cycle = -1; }
          q.fresh[c] = true; res[l].replaced++; res[l].needless += !broken; v[m.regs[c][0]] ^= (W)1 << l;  // the new copy does not fit yet: the others fill it
        }
        q.tests++; q.since = cycle + 1 - q.paused;
        if (r[l].only) { res[l].end = 4; open &= ~((W)1 << l); }
      }
    }
  }
};
static std::vector<Result> go(const Arbiter &m, const std::vector<Run> &runs) {
  const_cast<Arbiter &>(m).fan();
  std::vector<Result> res(runs.size()); std::atomic<size_t> next{0}; std::vector<std::thread> pool;
  const char *limit = getenv("THREADS"); const int threads = limit ? atoi(limit) : std::max(1u, std::min(32u, std::thread::hardware_concurrency() * 2 / 3));
  for (int t = 0; t < threads; t++) pool.emplace_back([&] {
    Machine x(m);
    for (size_t at; (at = next.fetch_add(64)) < runs.size();) if (m.design == 8) x.run8(&runs[at], std::min<size_t>(64, runs.size() - at), &res[at]); else x.run(&runs[at], std::min<size_t>(64, runs.size() - at), &res[at]);
  });
  for (auto &t : pool) t.join();
  return res;
}

// ---- the self-test: patterns and what a sound copy answers ---------------------------------------------------
static void random_case(std::mt19937_64 &rng, Ref &r, In &in, V &bits, const std::function<void(Ref &, In &)> &special = nullptr) {
  auto R = [&](int n) { return int(rng() % n); };
  auto none = [&] { r.count = r.sum0 = r.sum1 = r.sum2 = 0; }; auto one = [&] { none(); const int k = R(64 + IB + CB); if (k < 32) r.sum0 = 1u << k; else if (k < 64) r.sum1 = 1u << (k - 32); else if (k < 64 + IB) r.sum2 = 1 << (k - 64); else r.count = 1 << (k - 64 - IB); };  // nothing waits; one single bit says that something does
  r.stage = R(STAGES + 1); r.fin[0] = R(2); r.fin[1] = R(2); r.tries = R(4); r.attempts = R(3) ? R(16) : 15; r.blind = R(8); r.since = R(8) ? R(1 << SB) : LIMIT ^ (R(2) ? 0 : 1 << R(SB));
  r.reset = R(4) ? 0 : R(8); r.pend = !R(4); r.round = R(2) ? WALK - 1 : R(WALK); r.done = !R(30); r.stopped = !R(30);
  r.arr[0] = R(4); r.arr[1] = R(4); r.spare = R(4);
  r.weak[0] = R(2); r.weak[1] = R(2); r.count = R(4) ? R(1 << CB) : (1 << CB) - 1; r.sum0 = rng(); r.sum1 = rng(); r.sum2 = R(1 << IB); if (!R(3)) none(); else if (!R(4)) one();
  in.alert = !R(8); in.alert2 = !R(8); in.valid = R(5) > 0; in.kind = R(12) ? R(5) : R(8); in.idx = R(HELD); in.walk = R(4) > 0; in.walk2 = R(4) > 0; in.data = rng();
  if (in.kind == MIRROR && R(4)) r.fin[1] = 0; if (in.kind == PORT && R(4)) r.fin[0] = 0;
  if (!R(6)) r.stage = R(8); if (!R(6)) { r.since = (1 << R(SB + 1)) - 1; r.reset = r.pend = r.done = r.stopped = in.alert = in.alert2 = 0; if (R(2)) in.valid = 0; } else if (!R(6)) { r.round = (1 << R(RB + 1)) - 1; r.pend = 1; r.reset = r.done = r.stopped = 0; }
  if ((in.kind == MSTAGE || in.kind == STAGE) && R(5)) { const int p = in.kind == MSTAGE; if (!R(3)) r.stage = R(8); in.data = r.stage + 1; if (p) in.data = ~in.data; r.fin[p] = !R(8); r.fin[!p] = R(4) > 0; none(); if (!R(3)) in.data ^= 1u << R(32); if (!R(4)) one(); }
  if (r.pend && R(3)) { if (!R(3)) r.stage = STAGES - 1; r.round = WALK - 1; r.done = r.stopped = 0; in.walk = in.walk2 = 1; if (!R(3)) in.walk = 0; if (!R(3)) in.walk2 = 0; }  // the end of a walk, when the outputs leave
  if (special) { r.reset = r.pend = r.done = r.stopped = r.fin[0] = r.fin[1] = 0; none(); r.since = 5; in.alert = in.alert2 = 0; in.valid = in.walk = in.walk2 = 1; special(r, in); }
  const int out = special || R(3) ? 0 : R(8);
  const int d0 = R(4), d1 = R(4), d2 = R(4); bits = pack(r, out, d0, d1, d2);
}
// Returns false if the answers depend on the copies that are not under test.
static V useful;  // if not empty: the patterns to keep, by number
static bool make_plan(Arbiter &m, int patterns, int seed = 5) {
  const int bits = m.regs[0].size() - 64, design = m.design; Machine x(m); std::mt19937_64 rng(seed); auto R = [&](int n) { return int(rng() % n); }; bool apart = true;
  V singles; for (int i = 0; i < 3 * bits; i++) singles.push_back(i); std::shuffle(singles.begin(), singles.end(), rng); size_t single = 0;
  for (auto &p : m.plan) p.clear();
  auto list = [&](int c) { const TestPins &p = m.tp[c]; V v; for (const V *q : {&p.side[0], &p.row[0], &p.parity[0], &p.side[1], &p.row[1], &p.parity[1], &p.judge}) v.insert(v.end(), q->begin(), q->end()); v.push_back(p.who[(c + 1) % 3]); v.push_back(p.who[(c + 2) % 3]); v.push_back(p.who2[(c + 1) % 3]); v.push_back(p.who2[(c + 2) % 3]); for (auto &q : p.fresh) v.insert(v.end(), q.begin(), q.end()); return v; };  // the last two, on the copy under test only: it must hold its state
  auto inputs = [&](int c) { return m.pins[c].all(); };
  const int rows = m.tp[0].row[0].size(), half = SIDE + rows + 64;
  std::vector<V> own, side, mission;
  // Cases that chance hardly ever meets: comparisons in which one single bit is different, and every bit stored both ways.
  std::vector<std::function<void(Ref &, In &)>> special;
  for (int way = 0; way < 2; way++) {
    for (int i = 0; i < 32; i++) for (int kind : {PORT, MIRROR}) special.push_back([=](Ref &r, In &in) { const uint32_t v = way ? 1u << i : ~(1u << i); in.kind = kind; in.idx = way ? i % HELD : (37 * i + 11) % HELD; if (kind == MIRROR) r.fin[0] = i % 2; else r.fin[1] = i % 2; r.count = 1 + i % HELD; r.sum0 = way ? 0 : ~0u; r.sum1 = way ? 0x33333333u << i % 2 : 0; in.data = v; });
    for (int b = 0; b < 64 + IB + CB; b++) special.push_back([=](Ref &r, In &in) { in.kind = way ? MSTAGE : STAGE; r.fin[!way] = 1; r.stage = b % STAGES; in.data = r.stage + 1; if (way) in.data = ~in.data; if (b < 32) r.sum0 = 1u << b; else if (b < 64) r.sum1 = 1u << (b - 32); else if (b < 64 + IB) r.sum2 = 1 << (b - 64); else r.count = 1 << (b - 64 - IB); });
    for (int b = 0; b < 33; b++) special.push_back([=](Ref &r, In &in) { in.kind = way ? MSTAGE : STAGE; r.fin[!way] = 1; r.stage = b / 2 % STAGES; in.data = r.stage + 1; if (way) in.data = ~in.data; if (b < 32) in.data ^= 1u << b; });
  }
  for (int b = 0; b < SB; b++) for (int way = 0; way < 2; way++) special.push_back([=](Ref &r, In &in) { const int v = way ? int(LIMIT) ^ 1 << b : (1 << b) - 1; r.fin[0] = r.fin[1] = 0; r.since = std::min(v, (1 << SB) - 2); in.valid = 0; });  // the long counter, at the values that chance does not meet
  for (int b = 0; b < 8; b++) for (int way = 0; way < 3; way++) special.push_back([=](Ref &r, In &in) { r.stage = b; if (!way) { r.pend = 1; r.round = WALK - 1; in.walk = in.walk2 = 1; in.valid = 0; } else { in.kind = way == 1 ? STAGE : MSTAGE; r.fin[way == 1] = 1; in.data = (b + 1) % 8; if (way == 2) in.data = ~in.data; r.count = r.sum0 = r.sum1 = r.sum2 = 0; } });  // every number of stage, also those that a short program never meets
  for (int k = 0; k < patterns; k++) {
    const bool chosen_case = k % 5 == 3 && k / 5 < (int)special.size();
    Ref r; In in; V s; random_case(rng, r, in, s, chosen_case ? special[k / 5] : nullptr);
    const bool opposite = k % 5 == 3 && !chosen_case && k / 5 < (int)special.size() + 24;
    if (opposite && k / 5 % 2) for (int &b : s) b ^= 1;  // also the bits that are almost always 0
    V sum(64, 0), pins(2 * half + 14, 0); sum[0] = 1; for (int i = 0; i < bits; i++) sum[column(i, design)] ^= s[i]; s.insert(s.end(), sum.begin(), sum.end());
    int broken = 0;  // bit 0: own, 1 and 2: the two views
    if (k % 5 < 3 && single < singles.size()) {
      const int i = singles[single] % bits, pair = singles[single] / bits, q = pair == 2; single++;
      pins[q * half + i % SIDE] = 1; pins[q * half + SIDE + i / SIDE] = 1; broken = pair == 0 ? 4 : pair == 1 ? 1 : 2;
    } else if (opposite) {  // both others say the opposite of everything
      for (int q = 0; q < 2; q++) for (int i = 0; i < SIDE + rows; i++) pins[q * half + i] = 1;
    } else if (!chosen_case) {
      for (int q = 0; q < 2; q++) if (R(2)) { for (int i = 0; i < SIDE; i++) pins[q * half + i] = R(2); for (int i = 0; i < rows; i++) pins[q * half + SIDE + i] = R(2); }
      if (!R(2)) broken = R(8);
      // The order to hold, also to one computation alone: they must be seen to disagree.
      if (!R(3)) { const int q = R(2), which = R(3); pins[2 * half + 4 + q] = which != 1; pins[2 * half + 6 + q] = which != 2; }
      if (R(2)) for (int i = 0; i < 3; i++) pins[2 * half + 8 + i] = pins[2 * half + 11 + i] = R(2);
    }
    for (int q = 0; q < 2; q++) {
      for (int i = 0; i < bits; i++) pins[q * half + SIDE + rows + column(i, design)] ^= pins[q * half + i % SIDE] & pins[q * half + SIDE + i / SIDE];
    }
    if (broken & 1) { const int p = R(64); s[bits + p] ^= 1; for (int q = 0; q < 2; q++) pins[q * half + SIDE + rows + p] ^= 1; }  // the views start from the own registers
    for (int q = 0; q < 2; q++) if (broken >> (q + 1) & 1) pins[q * half + SIDE + rows + R(64)] ^= 1;
    for (int i = 0; i < 4; i++) pins[2 * half + i] = chosen_case || R(10) > 0;
    V w = {in.alert, in.valid, in.walk}; for (int i = 0; i < 3; i++) w.push_back(in.kind >> i & 1); for (int i = 0; i < IB; i++) w.push_back(in.idx >> i & 1); for (int i = 0; i < 32; i++) w.push_back(in.data >> i & 1); w.push_back(in.walk2); w.push_back(in.alert2);
    own.push_back(s); side.push_back(pins); mission.push_back(w);
  }
  V number; for (int k = 0; k < patterns; k++) number.push_back(k);
  if (!useful.empty()) {
    number.clear(); for (int i : useful) if (i < patterns) number.push_back(i);
    auto keep = [&](std::vector<V> &x) { std::vector<V> y; for (int i : useful) if (i < (int)x.size()) y.push_back(x[i]); x = y; };
    keep(own); keep(side); keep(mission); patterns = own.size();
  }
  for (int c = 0; c < 3; c++) {
    const V l = list(c), g = inputs(c); std::vector<V> reply(patterns, V(64)), seen(patterns, V(6)); V fits(patterns);
    for (int turn = 0; turn < 2; turn++) for (int at = 0; at < patterns; at += 64) {
      std::fill(x.v.begin(), x.v.end(), 0); x.v[1] = ~(W)0; const int many = std::min(64, patterns - at);
      for (int j = 1; j < 3; j++) for (int i : m.regs[(c + j) % 3]) x.v[i] = rng();
      for (int j = 0; j < 3; j++) x.v[m.tp[j].who[c]] = x.v[m.tp[j].who2[c]] = ~(W)0;
      for (int k = 0; k < many; k++) {
        const W b = (W)1 << k;
        for (int i = 0; i < bits + 64; i++) if (own[at + k][i]) x.v[m.regs[c][i]] |= b;
        for (size_t i = 0; i < l.size(); i++) if (side[at + k][i]) x.v[l[i]] |= b;
        for (size_t i = 0; i < g.size(); i++) if (mission[at + k][i]) x.v[g[i]] |= b;
      }
      x.gates(0, m.order.size());
      for (int k = 0; k < many; k++) {
        V p(64), o(6); for (int i = 0; i < 64; i++) p[i] = x.v[m.n.d[c * (bits + 64) + bits + i]] >> k & 1;
        for (int i = 0; i < 6; i++) o[i] = x.v[m.observed[c][i]] >> k & 1;
        V col = p; col[0] ^= 1; for (int i = 0; i < bits; i++) col[column(i, design)] ^= x.v[m.n.d[c * (bits + 64) + i]] >> k & 1;
        fits[at + k] = std::count(col.begin(), col.end(), 0) == 64;
        if (turn) apart &= p == reply[at + k] && o == seen[at + k]; else reply[at + k] = p, seen[at + k] = o;
      }
    }
    {  // First the copy alone is not told: it must stay in service, whatever is on the other wires.
      Step s; const TestPins &p = m.tp[c]; for (int j = 1; j < 3; j++) { s.first.push_back(m.tp[(c + j) % 3].who[c]); s.first.push_back(m.tp[(c + j) % 3].who2[c]); }
      s.first.push_back(p.load[0]); m.plan[c].push_back(s);
    }
    for (int k = 0; k <= patterns; k++) for (int part = 0; part < (k < patterns ? 2 : 1); part++) {
      Step s; s.trusted[c] = 0; const TestPins &p = m.tp[c]; for (int j = 0; j < 3; j++) { s.first.push_back(m.tp[j].who[c]); s.first.push_back(m.tp[j].who2[c]); }
      V expect(64, 0); int fit = 0; bool check = true, orders = false; V o(6, 0);
      if (!part) {  // load the next pattern, while the answer to the last one is compared
        s.first.push_back(p.load[0]); const V last = [&] { V q = own[0]; q[bits] ^= 1; return q; }(); const V &q = k < patterns ? own[k] : last;  // at the end a copy that does not fit: it is filled by the others
        if (k == patterns) { V sum(64, 0); for (int i = 0; i < bits; i++) sum[column(i, design)] ^= q[i]; for (int i = 0; i < bits; i++) if (q[i]) s.first.push_back(p.load[1 + i]); for (int i = 0; i < 64; i++) if (sum[i]) s.first.push_back(p.load[1 + bits + i]); }
        else for (int i = 0; i < bits + 64; i++) if (q[i]) s.first.push_back(p.load[1 + i]);
        check = k > 0; if (check) expect = reply[k - 1], fit = fits[k - 1];
      } else {
        for (size_t i = 0; i < l.size(); i++) if (side[k][i]) s.first.push_back(l[i]);
        for (size_t i = 0; i < g.size(); i++) if (mission[k][i]) s.second.push_back(g[i]);
        for (int i = 0; i < 64; i++) expect[i] = own[k][bits + i];
        o = seen[k]; fit = o[4]; orders = true;
        if (number[k] % 3 == 0 && number[k] % 5 != 3) { const int e = number[k] / 3 % 71; s.complain = true; if (e < 64) expect[e] ^= 1; else if (e == 64) fit ^= 1; else o[e - 65] ^= 1; }  // a false expectation: the watchers must complain
      }
      for (int j = 1; j < 3; j++) {
        const TestPins &w = m.tp[(c + j) % 3];
        for (int i = 0; i < 64; i++) if (expect[i]) s.first.push_back(w.expect[i]);
        if (fit) s.first.push_back(w.fit[0]);
        for (int i = 0; i < 6; i++) if (o[i]) s.first.push_back(w.orders[i]);
        if (check) s.first.push_back(w.check[0]);
        if (orders) s.first.push_back(w.check[1]);
      }
      m.plan[c].push_back(s);
    }
  }
  return apart;
}

// The pattern memories of design 8, from the patterns made for 7.
static void make_rom(Arbiter &m, int patterns) {
  Arbiter t(7); make_plan(t, patterns); const int steps = t.plan[0].size(); std::map<int, std::pair<int, int>> to;  // wire of 7 -> wire of 8, place
  auto pair = [&](const V &a, const V &b, int c) { for (size_t i = 0; i < a.size(); i++) to[a[i]] = {b[i], c}; };
  for (int c = 0; c < 3; c++) {
    const TestPins &a = t.tp[c], &b = m.tp[c]; pair(a.load, b.load, c); pair(a.judge, b.judge, c); pair(a.expect, b.expect, c); pair(a.fit, b.fit, c); pair(a.orders, b.orders, c); pair(a.check, b.check, c);
    for (int q = 0; q < 2; q++) { pair(a.side[q], b.side[q], c); pair(a.row[q], b.row[q], c); pair(a.parity[q], b.parity[q], c); pair(a.fresh[q], b.refresh[q], c); }
    m.rom[c].assign(3 * steps, V());
  }
  for (int cut = 0; cut < 3; cut++) for (int k = 0; k < steps; k++) {
    const Step &s = t.plan[cut][k]; const int at = cut * steps + k; auto has = [&](int i) { return std::find(s.first.begin(), s.first.end(), i) != s.first.end(); };
    for (int i : s.first) if (to.count(i)) m.rom[to[i].second][at].push_back(to[i].first);
    const TestPins &a = t.tp[cut], &b = m.tp[cut]; V &own = m.rom[cut][at];
    for (int z = 0; z < 3; z++) if (z != cut) { if (has(a.who[z])) own.push_back(b.force[0][z]); if (has(a.who2[z])) own.push_back(b.force[1][z]); }
    if (!has(a.who[cut])) own.push_back(b.quiet[0]);
    if (!has(a.who2[cut])) own.push_back(b.quiet[1]);
    const V in = t.pins[cut].all();
    for (int i : s.second) own.push_back(b.mission[std::find(in.begin(), in.end(), i) - in.begin()]);
    for (int c = 0; c < 3; c++) { const V &g = m.tp[c].flags; if (s.complain) m.rom[c][at].push_back(g[0]); for (int z = 0; z < 3; z++) if (s.trusted[z] && z != cut) m.rom[c][at].push_back(g[1 + z]); if (k == steps - 1) m.rom[c][at].push_back(g[4]); }
  }
  // The sixth answer also tells whether the two computations are found different: what is expected comes from the sound circuit.
  Machine x(m); for (int cut = 0; cut < 3; cut++) {
    V at; for (int k = 1; k < steps; k++) { const V &w = m.rom[(cut + 1) % 3][cut * steps + k]; if (std::count(w.begin(), w.end(), m.tp[(cut + 1) % 3].check[1])) at.push_back(cut * steps + k); }
    for (size_t from = 0; from < at.size(); from += 64) {
      const int many = std::min<size_t>(64, at.size() - from); std::fill(x.v.begin(), x.v.end(), 0); x.v[1] = ~(W)0;
      for (int c = 0; c < 3; c++) { x.v[m.ctl[c][0]] = ~(W)0; for (int i = 0; i < 2; i++) x.v[m.ctl[c][1 + i]] = cut >> i & 1 ? ~(W)0 : 0; }
      std::map<int, int> load; for (size_t i = 0; i < m.regs[cut].size(); i++) load[m.tp[cut].load[1 + i]] = m.regs[cut][i];
      for (int l = 0; l < many; l++) { for (int i : m.rom[cut][at[from + l] - 1]) if (load.count(i)) x.v[load[i]] |= (W)1 << l; for (int c = 0; c < 3; c++) for (int i : m.rom[c][at[from + l]]) x.v[i] |= (W)1 << l; }
      x.gates(0, m.order.size());
      for (int l = 0; l < many; l++) if (x.v[m.twin[cut].any] >> l & 1) for (int j = 1; j < 3; j++) { const int c = (cut + j) % 3, o = m.tp[c].orders[5]; V &w = m.rom[c][at[from + l]]; auto f = std::find(w.begin(), w.end(), o); if (f == w.end()) w.push_back(o); else w.erase(f); }
    }
  }
  for (int c = 0; c < 3; c++) for (auto &w : m.rom[c]) { std::sort(w.begin(), w.end()); w.erase(std::unique(w.begin(), w.end()), w.end()); if (w.size() % 2 == 0) w.push_back(m.tp[c].sum[0]); }
}

// ---- checks and campaigns -----------------------------------------------------------------------------------
static bool rules() {
  bool good = true; auto say = [&](const char *what, bool ok) { printf("%s: %s\n", what, ok ? "right" : "WRONG"); good &= ok; };
  // The netlist against the rules, from random states and random inputs, with one arbiter and with three.
  for (int design : {1, 3, 4, 6, 7}) {
    Arbiter m(design); std::atomic<long> bad{0}, stops{0}, goes{0}; std::vector<std::thread> pool;
    for (int part = 0; part < 24; part++) pool.emplace_back([&, part] { Machine x(m); std::mt19937_64 rng(700 + part);
    for (int k = 0; k < 2500; k++) {
      Ref r; In in; auto R = [&](int n) { return int(rng() % n); };
      r.stage = R(8); r.fin[0] = R(2); r.fin[1] = R(2); r.tries = R(4); r.attempts = R(16); r.blind = R(8); r.since = R(20) ? R(LIMIT) : LIMIT;
      r.reset = R(4) ? 0 : R(5); r.pend = !R(4); r.round = R(3) ? WALK - 1 : R(WALK); r.done = !R(30); r.stopped = !R(30);
      r.arr[0] = R(4); r.arr[1] = R(4); r.spare = R(4);
      if (r.tries == 3) r.tries = 2;
      if (r.stage > STAGES) r.stage = STAGES;
      r.weak[0] = R(2); r.weak[1] = R(2); if (R(2)) { r.count = R(3) ? R(1 << CB) : (1 << CB) - 1; r.sum0 = R(2) ? rng() : 0; r.sum1 = R(2) ? rng() : 0; r.sum2 = R(2) ? R(1 << IB) : 0; } else if (!R(4)) { const int k = R(64 + IB); if (k < 32) r.sum0 = 1u << k; else if (k < 64) r.sum1 = 1u << (k - 32); else r.sum2 = 1 << (k - 64); }
      in.alert = !R(16); in.alert2 = !R(16); in.valid = R(5) > 0; in.kind = R(20) ? R(5) : R(8); in.idx = R(1 << IB); in.walk = R(4) > 0; in.data = rng();
      in.walk2 = R(4) > 0; if (in.kind == MIRROR && R(4)) r.fin[1] = 0;
      if (in.kind == STAGE || in.kind == MSTAGE) { if (R(4)) { in.data = r.stage + 1; if (!R(6)) in.data ^= 1u << R(32); if (in.kind == MSTAGE) in.data = ~in.data; } if (R(4)) r.fin[in.kind == MSTAGE] = 0; }
      V bits = pack(r);
      V sums(64, 0); sums[0] = design >= 7; for (size_t i = 0; i < bits.size(); i++) sums[column(i, design)] ^= bits[i];
      bits.insert(bits.end(), sums.begin(), sums.end());
      x.v[1] = ~(W)0;
      for (int c = 0; c < m.copies; c++) {
        for (size_t i = 0; i < m.regs[c].size(); i++) x.v[m.regs[c][i]] = bits[i];
        const Pins &p = m.pins[c]; x.v[p.alert] = in.alert; x.v[p.valid] = in.valid; x.v[p.walk] = in.walk;
        for (int i = 0; i < 3; i++) x.v[p.kind[i]] = in.kind >> i & 1;
        for (int i = 0; i < IB; i++) x.v[p.idx[i]] = in.idx >> i & 1;
        for (int i = 0; i < 32; i++) x.v[p.data[i]] = in.data >> i & 1;
        x.v[p.walk2] = in.walk2; x.v[p.alert2] = in.alert2;
      }
      x.gates(0, m.order.size());
      const bool yes = r.decide(in); (yes ? goes : stops)++; r.step(in, yes);
      for (int c = 0; c < m.copies; c++) {
        const V d(m.n.d.begin() + c * m.regs[0].size(), m.n.d.begin() + (c + 1) * m.regs[0].size());
        const V e = pack(r); bool same = true; for (size_t i = 0; i < e.size(); i++) same &= int(x.v[d[i]] & 1) == e[i];
        const Orders &o = m.seen[c].o;
        same &= int(x.v[o.save] & 1) == r.save && int(x.v[o.restore] & 1) == r.restore && int(x.v[o.img] & 1) == r.img;
        bad += !same;
      }
    } });
    for (auto &p : pool) p.join();
    char t[120]; snprintf(t, sizeof t, "design %d equals the rules in 60000 random steps (%ld go on, %ld stop, %ld differ)", design, goes.load(), stops.load(), bad.load());
    say(t, !bad && stops > 5000 && goes > 5000);
  }
  return good;
}
static bool check() {
  bool good = rules(); auto say = [&](const char *what, bool ok) { printf("%s: %s\n", what, ok ? "right" : "WRONG"); good &= ok; };
  for (int design = 1; design <= 7; design++) {
    Arbiter m(design); std::vector<Run> runs;
    for (int s = 0; s < SCENES; s++) for (int e = 0; e < STAGES; e++) { Run r; r.scene = s; r.stage = e; runs.push_back(r); }
    bool fine = true; std::string t = "design " + std::to_string(design) + " without faults ends right in every scene, cycles";
    auto res = go(m, runs);
    for (size_t i = 0; i < runs.size(); i++) { fine &= res[i].end == 1 && !res[i].wrong && !res[i].noticed; if (i % 4 == 0) t += " " + std::to_string(res[i].cycles); }
    say(t.c_str(), fine);
    if (m.copies == 3) { bool eq = m.nodes[0].size() == m.nodes[1].size() && m.nodes[0].size() == m.nodes[2].size();
      for (size_t i = 0; eq && i < m.nodes[0].size(); i++) for (int c = 1; c < 3; c++) eq &= m.n.op[m.nodes[0][i]] == m.n.op[m.nodes[c][i]] && m.n.group[m.nodes[0][i]] == m.n.group[m.nodes[c][i]];
      say("  the three copies are the same circuit", eq); }
  }
  // Lanes do not disturb each other: the same runs alone and 64 at a time.
  std::mt19937_64 rng(7); Arbiter m(4); std::vector<Run> many; for (int i = 0; i < 256; i++) { Run r; r.f[0] = {m.nodes[i % 3][rng() % m.nodes[0].size()], int(rng() % 300), i % 3 ? 0 : 3}; r.scene = i % SCENES; r.stage = i % 4; many.push_back(r); }
  auto together = go(m, many); bool eq = true;
  std::vector<Result> alone(many.size()); std::vector<std::thread> pool;
  for (int t = 0; t < 32; t++) pool.emplace_back([&, t] { Machine x(m); for (size_t i = t; i < many.size(); i += 32) x.run(&many[i], 1, &alone[i]); });
  for (auto &p : pool) p.join();
  for (size_t i = 0; i < many.size(); i++) { const Result &one = alone[i]; eq &= one.end == together[i].end && one.cycles == together[i].cycles && one.wrong == together[i].wrong && one.noticed == together[i].noticed; }
  say("256 faults give the same alone and together", eq);
  return good;
}
struct Tally { long runs = 0, right = 0, stopped = 0, hung = 0, wrong = 0, unseen = 0;
  void add(const Result &r) { runs++; if (r.wrong) wrong++; else if (r.end == 1) { right++; unseen += !r.noticed; } else if (r.end == 2) stopped++; else hung++; }
  void print(const std::string &name) const { printf("{\"campaign\": \"%s\", \"runs\": %ld, \"right\": %ld, \"stopped\": %ld, \"never ends\": %ld, \"wrong\": %ld, \"right, copies never differ\": %ld}\n", name.c_str(), runs, right, stopped, hung, wrong, unseen); fflush(stdout); } };
static void report(const Arbiter &m, const std::string &name, const std::vector<Run> &runs, bool groups) {
  auto res = go(m, runs); Tally all, by[GROUPS]; std::map<int, long> places;
  for (size_t i = 0; i < runs.size(); i++) { all.add(res[i]); by[m.n.group[runs[i].f[0].node]].add(res[i]); if (res[i].wrong) places[runs[i].f[0].node]++; }
  const std::string d = "design " + std::to_string(m.design) + ", " + name;
  all.print(d);
  if (m.design >= 6 && getenv("SHOW")) for (size_t i = 0, k = 0; i < runs.size() && k < 12; i++) if (res[i].wrong || res[i].end != 1) {
    const Fault &q = runs[i].f[0]; std::string used;
    for (size_t j = 0; j < m.n.d.size(); j++) if (m.n.d[j] == q.node) used += " next of register " + std::to_string(j);
    printf("  # %s: node %d op %d group %s copy %d, inputs %d (%d) %d (%d), cycle %d how %d scene %d stage %d -> end %d wrong %d at %d%s\n", name.c_str(), q.node, m.n.op[q.node], GROUP[m.n.group[q.node]], m.n.dom[q.node],
           m.n.a[q.node], m.n.op[m.n.a[q.node]], m.n.b[q.node], m.n.op[m.n.b[q.node]], q.cycle, q.how, runs[i].scene, runs[i].stage, res[i].end, res[i].wrong, res[i].cycles, used.c_str()); k++; }
  if (all.wrong) printf("{\"campaign\": \"%s\", \"different places with a wrong result\": %zu}\n", d.c_str(), places.size());
  if (groups) for (int g = 0; g < GROUPS; g++) if (by[g].runs) by[g].print(d + ", in: " + GROUP[g]);
}
static void campaign(int points, int only) {
  for (int design = 1; design <= 6; design++) {
    if (only && design != only) continue;
    Arbiter m(design); std::mt19937_64 rng(100 + design); std::vector<int> length;
    { std::vector<Run> r; for (int s = 0; s < SCENES; s++) for (int e = 0; e < STAGES; e++) { Run x; x.scene = s; x.stage = e; r.push_back(x); } for (auto &q : go(m, r)) length.push_back(q.cycles); }
    auto scene = [&](Run &r) { r.scene = rng() % SCENES; r.stage = rng() % STAGES; return int(rng() % length[r.scene * STAGES + r.stage]); };
    V all; for (auto &c : m.nodes) all.insert(all.end(), c.begin(), c.end());
    if (design == 5) all = m.nodes[3];  // the rest is design 4
    std::vector<Run> once, good;
    for (int i : all) for (int k = 0; k < points; k++) { Run r; r.f[0] = {i, 0, 0}; r.f[0].cycle = scene(r); once.push_back(r); }
    report(m, "one gate or register wrong for one cycle", once, true);
    for (int i : all) for (int how : {2, 3}) for (int s = 0; s < (design < 4 ? SCENES : 2); s++) { Run r; r.f[0] = {i, 0, how}; r.scene = design < 4 ? s : rng() % SCENES; r.stage = rng() % STAGES; good.push_back(r); }
    report(m, "one gate or register stuck for good", good, true);
    std::vector<Run> wires;
    if (design != 5) for (auto &p : m.nodes) for (int i : p) if (m.n.op[i] == PIN) for (int s = 0; s < SCENES; s++) { const int e = rng() % STAGES; for (int t = 0; t < length[s * STAGES + e]; t++) { Run r; r.scene = s; r.stage = e; r.f[0] = {i, t, 0}; wires.push_back(r); } }
    if (design != 5) report(m, "one input wire of one copy wrong, every cycle", wires, false);
    if (m.copies != 3 || design == 5) continue;
    const size_t each = m.nodes[0].size(); std::vector<Run> same, near, latent, regs2, worst, three;
    for (size_t k = 0; k < each; k++) for (int j = 0; j < points; j++) {
      Run r; const int c = rng() % 3, t = scene(r); r.f[0] = {m.nodes[c][k], t, 0}; r.f[1] = {m.nodes[(c + 1) % 3][k], t, 0};
      (m.n.op[r.f[0].node] == REG ? regs2 : same).push_back(r);
      Run q; const int u = scene(q); q.f[0] = {m.nodes[c][k], 0, 2 + int(rng() % 2)}; q.f[1] = {m.nodes[(c + 1) % 3][k], u, 0}; worst.push_back(q);
      Run z; const int w = scene(z); for (int i = 0; i < 3; i++) z.f[i] = {m.nodes[i][k], w, 0}; three.push_back(z);
    }
    report(m, "same gate in two copies, same cycle", same, true);
    report(m, "same register in two copies, same cycle", regs2, false);
    report(m, "same place in all three copies, same cycle", three, false);
    report(m, "one place stuck, then the same place wrong in another copy", worst, false);
    for (size_t k = 0; k < each * points; k++) {
      Run r; const int c = rng() % 3, t = scene(r); r.f[0] = {m.nodes[c][rng() % each], t, 0}; r.f[1] = {m.nodes[(c + 1) % 3][rng() % each], t, 0}; near.push_back(r);
      Run q; const int u = scene(q); q.f[0] = {m.nodes[c][rng() % each], 0, 2 + int(rng() % 2)}; q.f[1] = {m.nodes[(c + 1) % 3][rng() % each], u, 0}; latent.push_back(q);
    }
    report(m, "two different places in two copies, same cycle", near, false);
    report(m, "one place stuck, then another copy wrong for one cycle", latent, false);
  }
}
// Which lasting faults the self-test finds: 64 patterns at once, and only the gates that a fault reaches are
// computed again. Each pattern is loaded, answered and compared, from a state in which the other two are sound.
struct Cover {
  const Arbiter &m; std::vector<int> from, to, reg_from, reg_to; std::vector<W> good[3]; W lanes = 0; int copy = 0, parts = 3; std::vector<char> used;  // used: patterns that were the first to find something
  explicit Cover(const Arbiter &m) : m(m) {
    const Net &n = m.n; const size_t N = n.op.size(); from.assign(N + 1, 0); reg_from.assign(N + 1, 0);
    for (int turn = 0; turn < 2; turn++) {
      std::vector<int> at(from), rat(reg_from);
      for (int i : m.order) for (int q = 0; q < (n.op[i] == NOT ? 1 : 2); q++) { const int x = q ? n.b[i] : n.a[i]; if (turn) to[at[x]++] = i; else from[x + 1]++; }
      for (size_t i = 0; i < n.d.size(); i++) if (turn) reg_to[rat[n.d[i]]++] = i; else reg_from[n.d[i] + 1]++;
      if (!turn) { for (size_t i = 0; i < N; i++) from[i + 1] += from[i], reg_from[i + 1] += reg_from[i]; to.resize(from[N]); reg_to.resize(reg_from[N]); }
    }
  }
  void batch(int c, int at, int many, std::vector<Fault> &left) {
    const Net &n = m.n; Machine x(m); copy = c; lanes = many == 64 ? ~(W)0 : ((W)1 << many) - 1;
    x.v[1] = ~(W)0; for (size_t i = 0; i < n.regs.size(); i++) x.v[n.regs[i]] = n.init[i] ? ~(W)0 : 0;
    parts = at < 0 ? 1 : 3;  // at -1: the step before the patterns
    for (int part = 0; part < parts; part++) {
      for (size_t i = 0; i < n.op.size(); i++) if (n.op[i] == PIN) x.v[i] = 0;
      for (int j = 0; j < 3; j++) if (j != c) x.v[m.pins[j].walk] = x.v[m.pins[j].walk2] = ~(W)0;
      for (int k = 0; k < many; k++) { const Step &s = m.plan[c][at < 0 ? 0 : 1 + 2 * (at + k) + part]; for (int i : s.first) x.v[i] |= (W)1 << k; for (int i : s.second) x.v[i] |= (W)1 << k; }
      if (!part) for (auto &p : m.tp) for (int i : p.check) x.v[i] = 0;
      x.gates(0, m.order.size()); good[part] = x.v;
      std::vector<W> nx; for (int i : n.d) nx.push_back(x.v[i]);
      for (size_t i = 0; i < nx.size(); i++) x.v[n.regs[i]] = nx[i];
    }
    std::vector<char> found(left.size(), 0); std::atomic<size_t> next{0}; std::vector<std::thread> pool;
    for (int t = 0; t < 32; t++) pool.emplace_back([&] {
      std::vector<W> now(n.op.size()), dirty(n.op.size() / 64 + 1, 0); std::vector<int> stamp(n.op.size(), -1), changed; int tick = 0;
      for (size_t q; (q = next.fetch_add(256)) < left.size();) for (size_t i = q; i < std::min(q + 256, left.size()); i++) found[i] = one(left[i], now, dirty, stamp, changed, tick);
    });
    for (auto &t : pool) t.join();
    if (at >= 0) used.resize(std::max<size_t>(used.size(), at + 64), 0); if (at >= 0) for (char x : found) if (x) used[at + x - 1] = 1;
    std::vector<Fault> rest; for (size_t i = 0; i < left.size(); i++) if (!found[i]) rest.push_back(left[i]);
    left = rest;
  }
  int one(const Fault &f, std::vector<W> &now, std::vector<W> &dirty, std::vector<int> &stamp, std::vector<int> &changed, int &tick) const {
    const Net &n = m.n; const W stuck = f.how == 3 ? ~(W)0 : 0; std::vector<std::pair<int, W>> state;
    for (int part = 0; part < parts; part++) {
      const std::vector<W> &g = good[part]; tick++; changed.clear(); size_t low = dirty.size();
      auto put = [&](int i, W v) { if (!((v ^ g[i]) & lanes)) return; now[i] = v; stamp[i] = tick; changed.push_back(i); for (int k = from[i]; k < from[i + 1]; k++) { const int o = to[k]; dirty[o >> 6] |= (W)1 << (o & 63); low = std::min<size_t>(low, o >> 6); } };
      for (auto &s : state) if (s.first != f.node) put(s.first, s.second);
      put(f.node, stuck);
      for (size_t w = low; w < dirty.size(); w++) while (dirty[w]) {
        const int i = int(w * 64) + __builtin_ctzll(dirty[w]); dirty[w] &= dirty[w] - 1; if (i == f.node) continue;
        const int a = n.a[i], b = n.b[i]; const W p = stamp[a] == tick ? now[a] : g[a], q = stamp[b] == tick ? now[b] : g[b];
        put(i, n.op[i] == NOT ? ~p : n.op[i] == AND ? p & q : n.op[i] == OR ? p | q : p ^ q);
      }
      W seen = 0; for (int j = 1; j < 3; j++) { const int w = m.complaint[(copy + j) % 3]; if (stamp[w] == tick) seen |= (now[w] ^ g[w]) & lanes; }
      for (auto &s : m.seen) for (int w : {s.fits, s.agree}) if (stamp[w] == tick) seen |= (now[w] ^ g[w]) & lanes;
      if (seen) return 1 + __builtin_ctzll(seen);
      state.clear(); for (int i : changed) for (int k = reg_from[i]; k < reg_from[i + 1]; k++) state.push_back({n.regs[reg_to[k]], now[i]});
    }
    return 0;
  }
  // Can one gate, wrong for one cycle, leave a copy with wrong registers that still fit? Counted for copy 0 over
  // many states: mode 0 all three at work, 1 the second under test, 2 the second does not fit.
  void deceived(int batches) {
    const Net &n = m.n; const int bits = m.regs[0].size() - 64, design = m.design; std::mt19937_64 rng(11);
    for (int mode = 0; mode < (design == 7 ? 3 : 1); mode++) {
      std::vector<std::atomic<char>> bad(n.op.size()); for (auto &b : bad) b = 0;
      for (int turn = 0; turn < batches; turn++) {
        Machine x(m); std::fill(x.v.begin(), x.v.end(), 0); x.v[1] = ~(W)0; lanes = ~(W)0;
        for (int k = 0; k < 64; k++) {
          Ref r; In in; V s; random_case(rng, r, in, s); V p(64, 0); p[0] = design >= 7; for (int i = 0; i < bits; i++) p[column(i, design)] ^= s[i]; s.insert(s.end(), p.begin(), p.end()); const W b = (W)1 << k;
          for (int c = 0; c < 3; c++) for (int i = 0; i < bits + 64; i++) if (s[i] ^ (c == 1 && mode && i == bits)) x.v[m.regs[c][i]] |= b;
          for (auto &q : m.pins) { if (in.alert) x.v[q.alert] |= b; if (in.valid) x.v[q.valid] |= b; if (in.walk) x.v[q.walk] |= b; if (in.walk2) x.v[q.walk2] |= b; if (in.alert2) x.v[q.alert2] |= b; for (int i = 0; i < 3; i++) { if (in.kind >> i & 1) x.v[q.kind[i]] |= b; if (in.idx >> i & 1) x.v[q.idx[i]] |= b; } for (int i = 0; i < 32; i++) if (in.data >> i & 1) x.v[q.data[i]] |= b; }
        }
        if (mode == 1) for (auto &q : m.tp) x.v[q.who[1]] = x.v[q.who2[1]] = ~(W)0;
        x.gates(0, m.order.size()); good[0] = x.v;
        std::atomic<size_t> next{0}; std::vector<std::thread> pool;
        for (int t = 0; t < 32; t++) pool.emplace_back([&] {
          std::vector<W> now(n.op.size()), dirty(n.op.size() / 64 + 1, 0); std::vector<int> stamp(n.op.size(), -1), changed; std::vector<W> apart(bits, 0); int tick = 0; const std::vector<W> &g = good[0];
          for (size_t q; (q = next.fetch_add(256)) < m.nodes[0].size();) for (size_t z = q; z < std::min(q + 256, m.nodes[0].size()); z++) {
            const int node = m.nodes[0][z]; if (bad[node]) continue; tick++; changed.clear(); size_t low = dirty.size();
            auto put = [&](int i, W v) { if (v == g[i]) return; now[i] = v; stamp[i] = tick; changed.push_back(i); for (int k = from[i]; k < from[i + 1]; k++) { const int o = to[k]; dirty[o >> 6] |= (W)1 << (o & 63); low = std::min<size_t>(low, o >> 6); } };
            put(node, ~g[node]);
            for (size_t w = low; w < dirty.size(); w++) while (dirty[w]) {
              const int i = int(w * 64) + __builtin_ctzll(dirty[w]); dirty[w] &= dirty[w] - 1; const int a = n.a[i], b = n.b[i]; const W p = stamp[a] == tick ? now[a] : g[a], q = stamp[b] == tick ? now[b] : g[b];
              put(i, n.op[i] == NOT ? ~p : n.op[i] == AND ? p & q : n.op[i] == OR ? p | q : p ^ q);
            }
            W col[64] = {}, diff = 0, odd = 0;
            for (int i : changed) for (int k = reg_from[i]; k < reg_from[i + 1]; k++) { const int r = reg_to[k]; const W e = now[i] ^ g[i];
              if (r >= 2 * (bits + 64)) { if (r < 3 * bits + 128) apart[r - 2 * (bits + 64)] ^= e; continue; }  // what the third copy does wrong too is a restart of all, not a deceit
              if (r >= bits + 64) continue; if (r < bits) { apart[r] ^= e; } col[r < bits ? column(r, design) : r - bits] ^= e; }
            for (W e : col) odd |= e;
            for (int i : changed) for (int k = reg_from[i]; k < reg_from[i + 1]; k++) { const int r = reg_to[k] % (bits + 64); if (r < bits) { diff |= apart[r]; apart[r] = 0; } }
            if (diff & ~odd) bad[node] = 1;
          }
        });
        for (auto &t : pool) t.join();
      }
      long count[GROUPS] = {}, sum = 0; for (int i : m.nodes[0]) if (bad[i]) count[n.group[i]]++, sum++;
      printf("design %d, mode %d: places of a copy that can leave it wrong but fitting: %ld of %zu (", design, mode, sum, m.nodes[0].size()); for (int g = 0; g < GROUPS; g++) if (count[g]) printf(" %s %ld", GROUP[g], count[g]); printf(" )\n");
      long shown = 0; for (int i : m.nodes[0]) if (bad[i] && n.group[i] != G_IN && shown++ < 6) printf("  node %d op %d %s dom %d\n", i, n.op[i], GROUP[n.group[i]], n.dom[i]);
    }
    fflush(stdout);
  }
};
// Which patterns of the first many are worth keeping: written to and read from a file.
static void choose(int patterns) {
  Arbiter m(7); std::vector<Fault> every; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) for (int how : {2, 3}) every.push_back({i, 0, how});
  auto sweep = [&](std::vector<Fault> left, std::vector<char> &used) { const int many = m.plan[0].size() / 2 - 1; Cover cover(m); used.assign(many + 64, 0);
    for (int c = 0; c < 3; c++) cover.batch(c, -1, 1, left);
    for (int at = 0; at < many; at += 64) for (int c = 0; c < 3; c++) cover.batch(c, at, std::min(64, many - at), left);
    for (size_t i = 0; i < cover.used.size() && i < used.size(); i++) used[i] = cover.used[i]; return left; };
  std::vector<char> keep(patterns + 64, 0), used; std::vector<Fault> left = every;
  for (int turn = 0; turn < 4; turn++) {  // what the shorter test loses is looked for again in the whole one
    useful.clear(); make_plan(m, patterns); const auto never = sweep(left, used); for (int i = 0; i < patterns; i++) keep[i] |= used[i];
    useful.clear(); for (int i = 0; i < patterns; i++) if (keep[i]) useful.push_back(i);
    make_plan(m, patterns); left = sweep(every, used); printf("%zu patterns of %d: %zu faults not found, with all of them %zu\n", useful.size(), patterns, left.size(), never.size()); fflush(stdout);
    if (left.size() <= never.size()) break;
  }
  FILE *f = fopen("figure.txt", "w"); fprintf(f, "%d\n", patterns); for (int i : useful) fprintf(f, "%d\n", i); fclose(f);
}
static int chosen() { FILE *f = fopen("figure.txt", "r"); int n = 0, i; if (!f || fscanf(f, "%d", &n) != 1) return 0; while (fscanf(f, "%d", &i) == 1) useful.push_back(i); fclose(f); return n; }
static void self_test(int patterns, int sample) {
  Arbiter m(7); if (!patterns) patterns = chosen();
  const bool apart = make_plan(m, patterns); patterns = m.plan[0].size() / 2 - 1; printf("patterns %d, steps per copy %zu, answers do not depend on the other copies: %s\n", patterns, m.plan[0].size(), apart ? "right" : "WRONG");
  std::vector<Run> fine; for (int s = 0; s < SCENES; s++) for (int e = 0; e < STAGES; e++) { Run r; r.scene = s; r.stage = e; r.test = 7; fine.push_back(r); }
  bool good = true; for (auto &q : go(m, fine)) good &= q.end == 1 && !q.wrong && !q.replaced && q.found < 0; printf("no faults, three self-tests in every scene: %s\n", good ? "right, no complaint" : "WRONG"); fflush(stdout);
  // Coverage: every gate, register and wire stuck at 0 and at 1.
  std::vector<Fault> left; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) for (int how : {2, 3}) left.push_back({i, 0, how});
  const std::vector<Fault> every = left; long all[GROUPS] = {}, lost[GROUPS] = {}; for (auto &r : left) all[m.n.group[r.node]]++;
  Cover cover(m); for (int c = 0; c < 3; c++) cover.batch(c, -1, 1, left);
  for (int at = 0; at < patterns; at += 64) {
    for (int c = 0; c < 3; c++) cover.batch(c, at, std::min(64, patterns - at), left);
    if (at < 256 || at / 64 % 8 == 7 || at + 64 >= patterns) printf("after %d patterns not found: %zu of %zu\n", std::min(at + 64, patterns), left.size(), every.size());
  }
  for (auto &r : left) lost[m.n.group[r.node]]++;
  for (int g = 0; g < GROUPS; g++) if (all[g]) printf("  %-10s %ld not found of %ld\n", GROUP[g], lost[g], all[g]);
  FILE *f = fopen(("non-trovati-" + std::to_string(patterns) + ".txt").c_str(), "w"); for (auto &r : left) fprintf(f, "%d %d %d %d %d %d %d\n", r.node, r.how, m.n.op[r.node], m.n.group[r.node], m.n.dom[r.node], m.n.a[r.node], m.n.b[r.node]); fclose(f); fflush(stdout);
  // The same answer from the complete machine, step after step, for some of them.
  if (!sample) return;
  std::mt19937_64 rng(3); std::vector<Run> some; std::vector<char> missed; std::map<std::pair<int, int>, bool> gone; for (auto &r : left) gone[{r.node, r.how}] = true;
  for (int i = 0; i < sample; i++) { Run r; r.f[0] = i % 2 && !left.empty() ? left[rng() % left.size()] : every[rng() % every.size()]; r.test = 1; r.only = true; some.push_back(r); missed.push_back(gone.count({r.f[0].node, r.f[0].how})); }
  auto res = go(m, some); long same = 0, more = 0, less = 0; for (size_t i = 0; i < some.size(); i++) { const bool no = res[i].found < 0; same += no == (bool)missed[i]; more += !no && missed[i]; less += no && !missed[i]; }
  printf("complete machine: %ld of %d the same, %ld found only by it, %ld missed only by it\n", same, sample, more, less);
}// The netlist and some runs with their results, for the second evaluator (controllo.cs).
static void dump(int design, int count) {
  Arbiter m(design); if (design == 7) make_plan(m, 20); const Net &n = m.n; std::mt19937_64 rng(4242 + design); std::vector<Run> runs; const int shared = m.nodes[3].size();
  auto line = [](auto &&v) { for (int x : v) printf("%d ", x); printf("\n"); };
  for (int i = 0; i < count; i++) {
    Run r; r.scene = rng() % SCENES; r.stage = rng() % STAGES; const int c = rng() % m.copies, how = i % 4 ? i % 4 : 0; const V &own = shared && i % 2 ? m.nodes[3] : m.nodes[c];
    const int k = rng() % own.size(); r.f[0] = {own[k], how == 0 || how == 1 ? int(rng() % 370) : 0, how == 1 ? 0 : how};
    if (m.copies == 3 && i % 3 == 0 && &own == &m.nodes[c]) r.f[1] = {m.nodes[(c + 1) % 3][k], r.f[0].how ? int(rng() % 370) : r.f[0].cycle, 0};
    if (i < SCENES * STAGES) { r = Run(); r.scene = i % SCENES; r.stage = i / SCENES; }
    if (design == 7) r.test = rng() % 8;
    runs.push_back(r);
  }
  const auto res = go(m, runs); printf("%d %d %zu %d\n", design, m.copies, m.seen.size(), count);
  line(n.op); line(n.a); line(n.b); line(n.regs); line(n.init); line(n.d);
  for (auto &p : m.pins) { line(p.all()); }
  for (auto &s : m.seen) { V v; for (auto f : {"fin", "reset", "pend", "done", "stopped", "arr0", "arr1"}) { const V &x = s.s.at(f); v.insert(v.end(), x.begin(), x.end()); }
    v.insert(v.end(), {std::max(s.fits, 0), std::max(s.agree, 0), s.o.save, s.o.restore, s.o.img});  // places 277 to 281
    line(v); }
  if (design == 7) {
    V owner; for (int x : n.dom) owner.push_back(x % 4); line(owner); line(m.complaint); for (int c = 0; c < 3; c++) { V x; for (auto &p : m.tp) for (auto &q : p.fresh) x.push_back(q[c]); line(x); } printf("%zu\n", m.plan[0].size());
    for (auto &p : m.plan) for (auto &q : p) { V v = {q.complain | q.trusted[0] << 1 | q.trusted[1] << 2 | q.trusted[2] << 3}; v.insert(v.end(), q.first.begin(), q.first.end()); v.push_back(-1); v.insert(v.end(), q.second.begin(), q.second.end()); line(v); }
  }
  for (size_t i = 0; i < runs.size(); i++) { const Run &r = runs[i]; for (auto &q : r.f) printf("%d %d %d ", q.node, q.cycle, q.how); printf("%d %d %d %d %d %d", r.scene, r.stage, res[i].end, res[i].cycles, res[i].wrong, res[i].noticed); if (design == 7) printf(" %d %d %d %d", r.test, res[i].replaced, res[i].needless, res[i].repeated); printf("\n"); }
}
// The work with the self-test in the middle of it.
static void tested(const std::string &what, int count) {
  Arbiter m(7); std::mt19937_64 rng(77); const bool whole = what == "worn"; const int seven = 7; std::vector<Run> runs;
  if (whole) make_plan(m, chosen()); else make_plan(m, 60);
  auto show = [&](const char *name, bool groups) {
    auto res = go(m, runs); Tally all, by[GROUPS]; long replaced = 0, needless = 0, repeated = 0;
    for (size_t i = 0; i < runs.size(); i++) { all.add(res[i]); if (groups) by[m.n.group[runs[i].f[0].node]].add(res[i]); replaced += res[i].replaced; needless += res[i].needless; repeated += res[i].repeated; }
    all.print(name); printf("{\"campaign\": \"%s\", \"tests repeated\": %ld, \"copies replaced\": %ld, \"of them sound\": %ld}\n", name, repeated, replaced, needless);
    if (groups) for (int g = 0; g < GROUPS; g++) if (by[g].runs) by[g].print(std::string(name) + ", in: " + GROUP[g]);
    if (all.right != all.runs) for (size_t i = 0, k = 0; i < runs.size() && k < 8; i++) if (res[i].wrong || res[i].end != 1) { k++; printf("#"); for (auto &q : runs[i].f) if (q.node >= 0) printf(" node %d op %d %s copy %d cycle %d how %d;", q.node, m.n.op[q.node], GROUP[m.n.group[q.node]], m.n.dom[q.node], q.cycle, q.how); printf(" scene %d stage %d end %d wrong %d replaced %d\n", runs[i].scene, runs[i].stage, res[i].end, res[i].wrong, res[i].replaced); }
    if (all.right != all.runs) { long by_replaced[4] = {}; for (size_t i = 0; i < runs.size(); i++) if (res[i].wrong || res[i].end != 1) by_replaced[std::min(3, res[i].replaced)]++; printf("# of those not right, by copies replaced before: 0: %ld, 1: %ld, 2: %ld, more: %ld\n", by_replaced[0], by_replaced[1], by_replaced[2], by_replaced[3]); }
    fflush(stdout); runs.clear();
  };
  std::vector<Run> plain; for (int s = 0; s < SCENES; s++) for (int e = 0; e < STAGES; e++) { Run x; x.scene = s; x.stage = e; x.test = seven; plain.push_back(x); }
  std::vector<int> length; if (!whole) for (auto &q : go(m, plain)) length.push_back(q.total);
  auto start = [&](Run &r) { r.scene = rng() % SCENES; r.stage = rng() % STAGES; r.test = seven; return whole ? 0 : int(rng() % length[r.scene * STAGES + r.stage]); };
  V all; for (int c = 0; c < 3; c++) all.insert(all.end(), m.nodes[c].begin(), m.nodes[c].end());
  if (what == "once") { for (int i : all) { Run r; r.f[0] = {i, start(r), 0}; runs.push_back(r); } show("self-test, one gate or register wrong for one cycle", true); }
  if (what == "stuck") { for (int i : all) for (int how : {2, 3}) { Run r; start(r); r.f[0] = {i, rng() % 2 ? 0 : int(rng() % 360), how}; runs.push_back(r); } show("self-test, one gate or register stuck for good", true); }
  if (what == "pairs") {
    const size_t each = m.nodes[0].size();
    for (int i = 0; i < count; i++) { Run r; const int c = rng() % 3, k = rng() % each, t = start(r); r.f[0] = {m.nodes[c][k], t, 0}; r.f[1] = {m.nodes[(c + 1) % 3][k], t, 0}; runs.push_back(r); }
    show("self-test, same gate in two copies, same cycle", false);
    for (int i = 0; i < count; i++) { Run r; const int c = rng() % 3, t = start(r); r.f[0] = {m.nodes[c][rng() % each], t, 0}; r.f[1] = {m.nodes[(c + 1) % 3][rng() % each], t, 0}; runs.push_back(r); }
    show("self-test, two different places in two copies, same cycle", false);
  }
  if (what == "mixed") {  // a lasting fault makes the test repeat; a passing one hits another copy at any moment, also in the second round
    const size_t each = m.nodes[0].size();
    for (int i = 0; i < count; i++) { Run r; const int c = rng() % 3, t = start(r); r.f[0] = {m.nodes[c][rng() % each], 0, 2 + int(rng() % 2)}; r.f[1] = {m.nodes[(c + 1 + rng() % 2) % 3][rng() % each], int(rng() % 2) * 366 + t, 0}; runs.push_back(r); }
    show("self-test, one place stuck and another copy wrong for one cycle", false);
  }
  if (whole) {  // lasting faults that pile up: one in each copy, in three stages one after the other
    V parts; for (size_t k = 0; k < m.nodes[0].size(); k++) if (m.n.group[m.nodes[0][k]] != G_TEST && m.n.op[m.nodes[0][k]] != PIN) parts.push_back(k);  // of the arbiter itself
    std::vector<Run> same; for (int i = 0; i < count; i++) { Run r; r.stage = 0; const int c = rng() % 3; for (int j = 0; j < 3; j++) r.f[j] = {m.nodes[(c + j) % 3][parts[rng() % parts.size()]], 86 * j + int(rng() % 75), 2 + int(rng() % 2)}; same.push_back(r); }
    // The same with faults only in the decisions, where a judge may already have been excluded when its copy is replaced.
    V judges; for (int k : parts) if (m.n.group[m.nodes[0][k]] == G_DEC) judges.push_back(k);
    std::vector<Run> two = same; for (auto &r : two) { const int c = rng() % 3; r.f[0].node = r.f[1].node = -1; r.f[1] = {m.nodes[c][judges[rng() % judges.size()]], 86 + int(rng() % 60), 2 + int(rng() % 2)}; r.f[2].node = m.nodes[(c + 1) % 3][judges[rng() % judges.size()]]; }
    const std::string part = getenv("PART") ? getenv("PART") : "all";
    if (part == "judges" || part == "all") for (bool w : {false, true}) { welcome = w; runs = two; for (auto &r : runs) { r.test = 6; r.f[1].cycle = 100000 + int(rng() % 60); r.f[2].cycle = 200000 + int(rng() % 60); r.f[0] = Fault(); } show(w ? "two judges broken, one after each self-test, new copies admitted again" : "two judges broken, one after each self-test, exclusion kept", false); }
    if (part == "between" || part == "all") { runs = same; for (auto &r : runs) { r.test = 6; for (int j : {1, 2}) r.f[j].cycle = 100000 * j + int(rng() % 60); } show("three lasting faults, one per copy, one between each self-test and the next", false); }
    if (part == "judges" || part == "between") return;
    for (int test : {0, 6}) { runs = same; for (auto &r : runs) r.test = test; show(test ? "three lasting faults, one per copy and stage, self-test after stages 1 and 2" : "three lasting faults, one per copy and stage, no self-test", false); }
  }
}
// What the gates that the self-test cannot judge compute, in words: reads the list written by selftest.
static void explain(const char *file, bool deep) {
  Arbiter m(7); const Net &n = m.n; std::map<int, std::string> name; const char *D[] = {"A", "B", "C"};
  for (int c = 0; c < 3; c++) {
    int k = 0; for (auto &x : FIELDS) for (int i = 0; i < x.width; i++) name[m.regs[c][k++]] = std::string(D[c]) + "." + x.name + (x.width > 1 ? "[" + std::to_string(i) + "]" : "");
    for (int i = 0; i < 64; i++) name[m.regs[c][k++]] = std::string(D[c]) + ".parity[" + std::to_string(i) + "]";
    const Pins &p = m.pins[c]; name[p.alert] = "alert"; name[p.valid] = "valid"; name[p.walk] = "walk"; name[p.walk2] = "walk2"; name[p.alert2] = "alert2"; for (int i = 0; i < 3; i++) name[p.kind[i]] = "kind" + std::to_string(i); for (int i = 0; i < IB; i++) name[p.idx[i]] = "idx" + std::to_string(i); for (int i = 0; i < 32; i++) name[p.data[i]] = "data" + std::to_string(i);
    const TestPins &q = m.tp[c]; const std::vector<std::pair<const V *, const char *>> all = {{&q.who, "who"}, {&q.who2, "who2_"}, {&q.load, "load"}, {&q.side[0], "side0_"}, {&q.side[1], "side1_"}, {&q.row[0], "row0_"}, {&q.row[1], "row1_"}, {&q.parity[0], "par0_"}, {&q.parity[1], "par1_"}, {&q.judge, "tj"}, {&q.expect, "expect"}, {&q.fit, "efit"}, {&q.orders, "eorder"}, {&q.check, "check"}};
    for (auto &z : all) for (size_t i = 0; i < z.first->size(); i++) name[(*z.first)[i]] = std::string(D[c]) + ":" + z.second + std::to_string(i);
    name[m.complaint[c]] = std::string(D[c]) + ":COMPLAINT"; const char *O[] = {"SAVE", "RESTORE", "IMG", "AGREE", "FITS", "SPLIT"}; for (int i = 0; i < 6; i++) name[m.observed[c][i]] = std::string(D[c]) + ":" + O[i];
  }
  for (size_t i = 0; i < n.d.size(); i++) if (!name.count(n.d[i])) name[n.d[i]] = "NEXT " + name[n.regs[i]];
  std::vector<V> users(n.op.size()); for (int i : m.order) { users[n.a[i]].push_back(i); if (n.op[i] != NOT) users[n.b[i]].push_back(i); }
  std::function<std::string(int, int, bool)> say = [&](int i, int deep, bool top) -> std::string {
    if (i < 2) return i ? "1" : "0"; if (!top && name.count(i)) return name[i]; if (!deep) return "#" + std::to_string(i);
    if (n.op[i] == NOT) return "~" + say(n.a[i], deep, false); if (n.op[i] > XOR) return name[i];
    return "(" + say(n.a[i], deep - 1, false) + (n.op[i] == AND ? " & " : n.op[i] == OR ? " | " : " ^ ") + say(n.b[i], deep - 1, false) + ")"; };
  FILE *f = fopen(file, "r"); int node, how, x; while (fscanf(f, "%d %d %d %d %d %d %d", &node, &how, &x, &x, &x, &x, &x) == 7) if (n.dom[node] % 4 == 0 || deep) {
    printf("%d stuck %d %s rail %d: %s%s  ->", node, how - 2, GROUP[n.group[node]], n.dom[node] / 4, name.count(node) ? (name[node] + " = ").c_str() : "", say(node, 4, true).c_str());
    for (size_t k = 0; k < users[node].size() && k < 3; k++) { const int u = users[node][k], o = n.a[u] == node ? n.b[u] : n.a[u]; printf(" [%d %s with %s]", u, n.op[u] == NOT ? "NOT" : n.op[u] == AND ? "AND" : n.op[u] == OR ? "OR" : "XOR", n.op[u] == NOT ? "" : say(o, 2, false).c_str()); }
    printf("%s\n", users[node].size() > 3 ? " ..." : ""); }
  fclose(f);
}
// Design 8: control of the test, spares, clocks and resets.
static void eight(const std::string &what, int count) {
  Arbiter m(8); const Net &n = m.n; std::mt19937_64 rng(808); make_rom(m, what == "dump" ? 20 : what == "whole" || what == "worn" || getenv("LONG") ? chosen() : 60); std::vector<Run> runs;
  auto show = [&](const std::string &name, bool groups) {
    const auto res = go(m, runs); Tally all, by[GROUPS]; long replaced = 0, needless = 0, repeated = 0, quiet = 0, memory = 0, per[GROUPS] = {}, sound[GROUPS] = {};
    for (size_t i = 0; i < runs.size(); i++) {
      all.add(res[i]); const int g = runs[i].f[0].node < 0 ? 0 : n.group[runs[i].f[0].node]; by[g].add(res[i]);
      replaced += res[i].replaced; needless += res[i].needless; sound[g] += res[i].needless; repeated += res[i].repeated; memory += res[i].memory; if (!res[i].replaced) quiet++, per[g]++;
    }
    all.print("design 8, " + name);
    printf("{\"campaign\": \"design 8, %s\", \"tests repeated\": %ld, \"copies replaced\": %ld, \"of them sound\": %ld, \"runs without a replacement\": %ld, \"pattern memory reported\": %ld}\n", name.c_str(), repeated, replaced, needless, quiet, memory);
    if (groups) for (int g = 0; g < GROUPS; g++) if (by[g].runs) { by[g].print("design 8, " + name + ", in: " + GROUP[g]); printf("  without a replacement: %ld, sound copies replaced: %ld\n", per[g], sound[g]); }
    for (size_t i = 0, k = 0; i < runs.size() && k < 14; i++) if (res[i].wrong || res[i].end != 1 || (res[i].needless && n.group[runs[i].f[0].node] != G_SWITCH && !m.is_test[runs[i].f[0].node])) {
      k++; printf("#"); for (auto &q : runs[i].f) if (q.node >= 0) printf(" node %d op %d %s dom %d cycle %d how %d unit %d;", q.node, n.op[q.node], GROUP[n.group[q.node]], n.dom[q.node], q.cycle, q.how, q.unit);
      printf(" scene %d stage %d test %d end %d wrong %d replaced %d repeated %d cycles %d total %d\n", runs[i].scene, runs[i].stage, runs[i].test, res[i].end, res[i].wrong, res[i].replaced, res[i].repeated, res[i].cycles, res[i].total);
    }
    fflush(stdout); runs.clear(); return res;
  };
  std::vector<Run> plain; for (int s = 0; s < SCENES; s++) for (int e = 0; e < STAGES; e++) { Run x; x.scene = s; x.stage = e; x.test = 7; plain.push_back(x); }
  if (what == "check") {
    // The gates of the switches are made when first needed, so not in the same order: count them by kind.
    std::map<std::array<int, 3>, long> kinds[3]; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) kinds[c][{n.op[i], n.group[i], n.dom[i] / 4}]++;
    const bool eq = kinds[0] == kinds[1] && kinds[0] == kinds[2];
    for (auto &q : kinds[0]) for (int c = 1; c < 3; c++) if (kinds[c][q.first] != q.second) printf("  op %d, %s, part %d: %ld in copy 0, %ld in copy %d\n", q.first[0], GROUP[q.first[1]], q.first[2], q.second, kinds[c][q.first], c);
    long g[GROUPS] = {}, r = 0, k = 0, fixed = 0; for (auto &c : m.nodes) for (int i : c) { g[n.group[i]]++; (n.op[i] == REG ? r : k) += n.op[i] != PIN; fixed += n.op[i] != PIN && m.hard[i]; }
    printf("gates %ld, registers %ld, not replaceable %ld, three copies the same circuit: %s |", k, r, fixed, eq ? "right" : "WRONG"); for (int i = 0; i < GROUPS; i++) printf(" %s %ld,", GROUP[i], g[i]); printf("\n");
    Arbiter o(7); std::vector<Run> p = plain; for (auto &x : p) x.test = 0; std::vector<int> base; for (auto &q : go(o, p)) base.push_back(q.cycles);
    for (int test : {0, 1, 7}) {
      runs = plain; for (auto &x : runs) x.test = test; const auto a = show(test == 7 ? "no faults, three self-tests" : test ? "no faults, one self-test" : "no faults, no self-test", false);
      bool same = true; for (size_t i = 0; i < a.size(); i++) same &= a[i].cycles == base[i]; printf("cycles of work the same as without self-tests: %s\n", same ? "right" : "different");
    }
    return;
  }
  if (const char *q = getenv("RUN")) {  // node,cycle,how,unit (three times; node -1: none),scene,stage,test
    Run r; r.only = true; sscanf(q, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", &r.f[0].node, &r.f[0].cycle, &r.f[0].how, &r.f[0].unit, &r.f[1].node, &r.f[1].cycle, &r.f[1].how, &r.f[1].unit, &r.f[2].node, &r.f[2].cycle, &r.f[2].how, &r.f[2].unit, &r.scene, &r.stage, &r.test);
    for (auto &h : r.f) if (h.node >= 0) printf("node %d op %d %s place %d inputs %d %d\n", h.node, n.op[h.node], GROUP[n.group[h.node]], n.dom[h.node], n.a[h.node], n.b[h.node]);
    runs = {r}; show("one run", false); return;
  }
  if (what == "dump") {  // the net, the pattern memories and some runs, for the second evaluator (controllo8.cs)
    V all, cells; for (int c = 0; c < 3; c++) all.insert(all.end(), m.nodes[c].begin(), m.nodes[c].end()); for (size_t i = 0; i < m.is_test.size(); i++) if (m.is_test[i]) cells.push_back(i);
    V few; for (int i : all) if (n.group[i] >= G_CTRL) few.push_back(i); const int steps = m.rom[0].size() / 3;
    for (int i = 0; i < count; i++) {
      Run r; r.scene = rng() % SCENES; r.stage = rng() % STAGES; r.test = rng() % 8; if (i < SCENES * STAGES) { r.scene = i % SCENES; r.stage = i / SCENES; runs.push_back(r); continue; }
      const V &from = i % 2 ? few : all; const int x = from[rng() % from.size()], kind = i % 8, early = rng() % 700, late = rng() % 360, clock[] = {6, 7, 8, 9, 10};
      if (kind < 2) r.f[0] = {x, early, 0}; else if (kind < 5) r.f[0] = {x, late, 2 + int(rng() % 2)}; else if (kind == 5) r.f[0] = {cells[rng() % cells.size()], int(rng() % (3 * steps)), 11};
      else { const int how = clock[rng() % 5], c = rng() % 3, k = rng() % m.regs[c].size(); r.f[0] = {m.regs[c][k], how == 7 || how == 9 ? late : early, kind == 6 ? how : how + 10}; }
      if (i % 3 == 0) r.f[1] = {all[rng() % all.size()], rng() % 2 ? 100000 + late % 60 : late, 2 + int(rng() % 2), int(rng() % 2)};
      runs.push_back(r);
    }
    const auto res = go(m, runs); auto line = [](auto &&v) { for (int q : v) printf("%d ", q); printf("\n"); };
    line(V{steps, count}); line(n.op); line(n.a); line(n.b); line(n.regs); line(n.init); line(n.d); line(n.dom); line(m.hard); line(cells);
    for (auto &p : m.pins) { line(p.all()); }
    for (auto &s : m.seen) { V v; for (auto f : {"fin", "reset", "pend", "done", "stopped", "arr0", "arr1"}) { const V &x = s.s.at(f); v.insert(v.end(), x.begin(), x.end()); } v.insert(v.end(), {s.fits, s.agree, s.o.save, s.o.restore, s.o.img}); line(v); }
    for (int c = 0; c < 3; c++) { V v = m.unit[c]; v.push_back(m.active[c]); v.push_back(m.tp[c].begin[0]); v.push_back(m.ctl[c][38]); line(v); line(m.state[c]); }
    for (int c = 0; c < 3; c++) for (auto &q : m.rom[c]) line(q);
    for (size_t i = 0; i < runs.size(); i++) { const Run &r = runs[i]; const Result &q = res[i]; for (int k = 0; k < 2; k++) printf("%d %d %d %d ", r.f[k].node, r.f[k].cycle, r.f[k].how, r.f[k].unit); printf("%d %d %d %d %d %d %d %d %d %d %d\n", r.scene, r.stage, r.test, q.end, q.cycles, q.wrong, q.replaced, q.needless, q.repeated, q.memory, q.total); }
    return;
  }
  std::vector<int> length; for (auto &q : go(m, plain)) length.push_back(q.total);
  auto start = [&](Run &r) { r.scene = rng() % SCENES; r.stage = rng() % STAGES; r.test = 7; return int(rng() % length[r.scene * STAGES + r.stage]); };
  V all, fresh; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) { all.push_back(i); if (n.group[i] == G_CTRL || n.group[i] == G_SWITCH || n.op[i] == PIN) fresh.push_back(i); }
  if (const char *e = getenv("EVERY")) for (V *x : {&all, &fresh}) { V some; for (size_t i = rng() % atoi(e); i < x->size(); i += atoi(e)) some.push_back((*x)[i]); *x = some; }  // a sample, one node out of EVERY
  if (what == "once") { for (int i : all) for (int k = 0; k < (n.group[i] >= G_CTRL ? 5 * count : count); k++) { Run r; r.f[0] = {i, start(r), 0}; runs.push_back(r); } show("one gate or register wrong for one cycle", true); }
  if (what == "stuck") { for (int i : all) for (int how : {2, 3}) { Run r; start(r); r.f[0] = {i, rng() % 2 ? 0 : int(rng() % 360), how}; runs.push_back(r); } show("one gate or register stuck for good", true); }
  if (what == "whole") {
    for (int i : count > 1 ? all : fresh) for (int how : {2, 3}) { Run r; r.test = 1; r.f[0] = {i, 0, how}; runs.push_back(r); }
    const auto keep = runs; const auto res = show(count > 1 ? "any node stuck, the whole self-test once" : "new parts stuck, the whole self-test once", true); FILE *f = fopen(count > 1 ? "non-visti-8-tutto.txt" : "non-visti-8.txt", "w");
    for (size_t i = 0; i < keep.size(); i++) if (!res[i].replaced) { const int x = keep[i].f[0].node; fprintf(f, "%d %d %d %d %d %d %d\n", x, keep[i].f[0].how, n.op[x], n.group[x], n.dom[x], n.a[x], n.b[x]); }
    fclose(f);
  }
  if (what == "clocks") {
    const char *name[] = {"misses one edge", "stops", "resets for one cycle", "resets for good", "has one edge too many"};
    for (int how = 6; how <= 10; how++) {
      const bool lasts = how == 7 || how == 9;
      for (int k = 0; k < count; k++) { Run r; const int t = start(r); r.f[0] = {m.ctl[rng() % 3][0], lasts ? int(rng() % 360) : t, how}; runs.push_back(r); }
      show(std::string("the clock or reset of one place: ") + name[how - 6], false);
      for (int k = 0; k < count; k++) { Run r; const int t = start(r), c = rng() % 3, size = m.regs[c].size(), i = rng() % (size + m.ctl[c].size()); r.f[0] = {i < size ? m.regs[c][i] : m.ctl[c][i - size], lasts ? int(rng() % 360) : t, how + 10}; runs.push_back(r); }
      show(std::string("the clock or reset of 64 registers of one copy: ") + name[how - 6], false);
    }
  }
  if (what == "rom") {
    V cells; for (size_t i = 0; i < m.is_test.size(); i++) if (m.is_test[i]) cells.push_back(i);
    for (int k = 0; k < count; k++) { Run r; start(r); r.f[0] = {cells[rng() % cells.size()], int(rng() % m.rom[0].size()), 11}; runs.push_back(r); }
    show("a wrong bit in a pattern memory", false);
  }
  if (what == "worn") {
    V own[3]; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) if (!m.hard[i]) own[c].push_back(i); auto one = [&](int c) { return own[c][rng() % own[c].size()]; };
    for (int i = 0; i < count; i++) { Run r; r.test = 6; const int c = rng() % 3; for (int j = 0; j < 3; j++) r.f[j] = {one((c + j) % 3), j ? 100000 * j + int(rng() % 60) : int(rng() % 75), 2 + int(rng() % 2)}; runs.push_back(r); }
    show("three lasting faults, one per copy, one between each self-test and the next", false);
    for (int i = 0; i < count; i++) { Run r; r.test = 7; const int c = rng() % 3; for (int j = 0; j < 2; j++) r.f[j] = {one(c), 0, 2 + int(rng() % 2), j}; runs.push_back(r); }
    show("a broken copy whose first spare is broken too", false);
    // What the self-test does not see of the control and of the switches (list written by whole), then a fault in another copy.
    if (FILE *f = fopen("non-visti-8.txt", "r")) {
      int x[7]; std::vector<std::pair<int, int>> quiet; while (fscanf(f, "%d %d %d %d %d %d %d", x, x + 1, x + 2, x + 3, x + 4, x + 5, x + 6) == 7) if (x[3] == G_CTRL || x[3] == G_SWITCH) quiet.push_back({x[0], x[1]});
      fclose(f); for (int g : {G_CTRL, G_SWITCH}) { for (auto &q : quiet) if (n.group[q.first] == g) { Run r; r.test = 7; r.f[0] = {q.first, 0, q.second}; r.f[1] = {one((n.dom[q.first] % 4 + 1 + rng() % 2) % 3), 100000 + int(rng() % 60), 2 + int(rng() % 2)}; runs.push_back(r); }
        show(std::string("a fault that the self-test does not see in the ") + GROUP[g] + ", then a lasting fault in another copy", false); }
    }
  }
}
#ifndef NO_MAIN
int main(int argc, char **argv) {
  const std::string what = argc > 1 ? argv[1] : "check";
  if (what == "eight") eight(argc > 2 ? argv[2] : "check", argc > 3 ? atoi(argv[3]) : 1);
  if (what == "check") return !check();
  if (what == "size") for (int d = 1; d <= 7; d++) { Arbiter m(d); long g[GROUPS] = {}, r = 0, k = 0; for (auto &c : m.nodes) for (int i : c) { g[m.n.group[i]]++; (m.n.op[i] == REG ? r : k) += m.n.op[i] != PIN; }
    printf("design %d: gates %ld, registers %ld |", d, k, r); for (int i = 0; i < GROUPS; i++) printf(" %s %ld,", GROUP[i], g[i]); printf("\n"); }
  if (what == "dump") dump(atoi(argv[2]), atoi(argv[3]));
  if (what == "selftest") self_test(argc > 2 ? atoi(argv[2]) : 4400, argc > 3 ? atoi(argv[3]) : 0);
  if (what == "trace") { Arbiter m(7); make_plan(m, 60); trace = true; Run r; r.f[0] = {atoi(argv[2]), atoi(argv[3]), atoi(argv[4])}; r.scene = atoi(argv[5]); r.stage = atoi(argv[6]); r.test = 7; go(m, {r});
    const Net &n = m.n; int i = r.f[0].node; printf("node %d dom %d inputs %d %d\n", i, n.dom[i], n.a[i], n.b[i]); for (int o : m.order) if (n.a[o] == i || (n.op[o] != NOT && n.b[o] == i)) printf("  goes to %d op %d %s dom %d\n", o, n.op[o], GROUP[n.group[o]], n.dom[o]); }
  if (what == "deceived") for (int d : {6, 7}) { Arbiter m(d); Cover(m).deceived(argc > 2 ? atoi(argv[2]) : 60); }
  if (what == "explain") explain(argv[2], argc > 3);
  if (what == "choose") choose(atoi(argv[2]));
  if (what == "once" || what == "stuck" || what == "pairs" || what == "mixed" || what == "worn") tested(what, argc > 2 ? atoi(argv[2]) : 0);
  if (what == "campaign") campaign(argc > 2 ? atoi(argv[2]) : 4, argc > 3 ? atoi(argv[3]) : 0);
}
#endif
