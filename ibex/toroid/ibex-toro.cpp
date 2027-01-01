// L'arbitro in porte logiche attorno a due veri Ibex, con le memorie custodite dal toro: anche indirizzi, canale e depositi sono
// porte (toro.v), e ogni porta e ogni cella puo' guastarsi. Solo dati simulati.
//
// Compilare con costruisci-toro.ps1, un programma alla volta (PROGRAM 1 crc, 2 matrix, 3 sort).
// Uso: toro-crc.exe rules | plain | size | choose N | campaign NAME COUNT [SEED] | cross N FILE   (SENZA_TORO=1: senza gli anelli diagonali)
//
// What is still a model: the clock and the power of the circuits of toro.v, the switch that joins guardians and memories (a broken
// wire of it looks like a broken wire of a memory, which is tested), the program image, the inputs, and the final receiver.
#include <algorithm>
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
#define NO_MAIN
#include "arbitro-toro.cpp"
#include "rete.h"
#include "sim.h"
#undef OUT  // Windows headers, included by Verilator, define it
#undef IN

static const uint32_t BASE = 0x00100000, WORDS = 2048;
static std::vector<uint32_t> image, inputs; static uint32_t results[OUT];
static bool load_program(const std::string &dir) {
  image.assign(WORDS, 0); FILE *f = fopen((dir + "/" NAME "-paths.bin").c_str(), "rb"); if (!f || !fread(image.data(), 1, WORDS * 4, f)) return false; fclose(f);
  f = fopen((dir + "/" NAME "-paths.in").c_str(), "r"); if (!f) return false; unsigned x; bool first = true; while (fscanf(f, "%u", &x) == 1) { if (!first) inputs.push_back(x); first = false; } fclose(f);
  // The right results, computed here in the plainest way and not by the simulated programs.
#if PROGRAM == 1
  uint32_t c = ~0u; for (int i = 0; i < 64; i++) { c ^= inputs[i / 4] >> 8 * (i % 4) & 255; for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1; if (i % 16 == 15) results[i / 16] = ~c; }
#elif PROGRAM == 2
  for (int i = 0; i < 6; i++) for (int j = 0; j < 6; j++) { uint32_t s = 0; for (int k = 0; k < 6; k++) s += inputs[6 * i + k] * inputs[36 + 6 * k + j]; results[6 * i + j] = s; }
#else
  std::vector<uint32_t> v = inputs; std::sort(v.begin(), v.end()); for (int i = 0; i < OUT; i++) results[i] = v[i];
#endif
  return true;
}

#include "board.h"

static std::vector<Result> traced(const Arbiter &m, const std::vector<Run> &runs, std::vector<uint64_t> &trace) {  // one run at a time, with the trace of the processor
  std::vector<Result> res(runs.size()); trace.assign(runs.size(), 0); std::atomic<size_t> next{0}; std::vector<std::thread> pool; const int threads = getenv("THREADS") ? atoi(getenv("THREADS")) : 32;
  for (int t = 0; t < threads; t++) pool.emplace_back([&] { Machine x(m); for (size_t i; (i = next++) < runs.size();) { x.run8(&runs[i], 1, &res[i]); trace[i] = static_cast<Board *>(x.around.get())->lane[0].trace(); } });
  for (auto &t : pool) t.join();
  return res;
}

int main(int argc, char **argv) {
  const std::string what = argc > 1 ? argv[1] : "plain"; const char *dir = getenv("PROGRAMS");
  if (!load_program(dir ? dir : "../ibex/build")) { fprintf(stderr, "no program\n"); return 2; }
  if (what == "rules") return !rules();
  if (what == "size") { for (int d : {1, 3, 6, 7, 8}) { Arbiter m(d); long g[GROUPS] = {}, r = 0, k = 0, ops[4] = {}; for (auto &c : m.nodes) for (int i : c) { g[m.n.group[i]]++; (m.n.op[i] == REG ? r : k) += m.n.op[i] != PIN; if (m.n.op[i] <= XOR) ops[m.n.op[i]]++; }
    printf("%s design %d: gates %ld, registers %ld, not %ld and %ld or %ld xor %ld |", NAME, d, k, r, ops[0], ops[1], ops[2], ops[3]); for (int i = 0; i < GROUPS; i++) printf(" %s %ld,", GROUP[i], g[i]); printf("\n"); } return 0; }
  if (what == "choose") { choose(atoi(argv[2])); return 0; }
  outside_of = [] { return new Board; };
  Arbiter m(8); const Net &n = m.n; const bool full = getenv("LONG"); m.fan(); make_rom(m, full ? chosen() : 60);
  if (what == "plain") {
    std::vector<Run> runs; for (int test : {0, 1, 2, 3}) { Run r; r.test = test; runs.push_back(r); }
    std::vector<uint64_t> trace; const auto res = traced(m, runs, trace);
    for (size_t i = 0; i < runs.size(); i++) printf("%s no faults, self-tests %d: end %d wrong %d cycles %d with the tests %d replaced %d trace %016llx\n", NAME, runs[i].test, res[i].end, res[i].wrong, res[i].cycles, res[i].total, res[i].replaced, (unsigned long long)trace[i]);
    printf("three uses of a bank in one cycle %ld, two at the second door %ld, longest log %ld; ", three_uses.load(), two_on_b.load(), longest_log.load());
    printf("longest stage %d, limit %d, steps of a self-test %zu\n", longest_stage.load(), int(LIMIT), m.rom[0].size()); return 0;
  }
  // Cycles in which a processor works, from the run without faults.
  std::vector<int> busy[2], both; int length = 0; { Machine x(m); struct Spy : Board { std::vector<int> *b, *c; void act(W open) override { Board::act(open); for (int p = 0; p < 2; p++) if (lane[0].side[p].run) b[p].push_back(lane[0].time); if (lane[0].side[0].run && lane[0].side[1].run) c->push_back(lane[0].time); } }; auto *s = new Spy; s->b = busy; s->c = &both; x.around.reset(s); Run r; Result q; x.run8(&r, 1, &q); length = q.cycles; }
  patience = 9 * length + 17 * (LIMIT + WALK);
#ifndef USE_VERILATOR
  const int flops = N_MAIN, main_flops = N_MAIN;
  V all, live; for (int c = 0; c < 3; c++) for (int i : m.nodes[c]) if (!m.is_test[i]) { all.push_back(i); if (!m.hard[i]) live.push_back(i); }
  const Nets &N_ = nets();
  auto make = [&](const std::string &name, int count, uint64_t seed) {
    std::mt19937_64 rng(seed); std::vector<Run> runs; auto R = [&](int k) { return int(rng() % k); };
    auto flip = [&](Run &r) { const int p = R(2); r.o = {1, busy[p][R(busy[p].size())], R(flops), 0, p, 0}; }; auto node = [&] { return all[R(all.size())]; };
    for (int i = 0; i < count; i++) {
      Run r; r.test = 0;
      if (name == "arbiter-once") r.f[0] = {node(), R(length), 0};
      if (name == "arbiter-stuck") r.f[0] = {node(), R(2) ? 0 : R(length), 2 + R(2)};
      if (name == "arbiter-stuck-test") { r.f[0] = {node(), 0, 2 + R(2)}; r.test = 1; }
      if (name == "ibex-once") flip(r);
      if (name == "ibex-stuck") r.o = {2, R(2) ? 0 : busy[0][R(busy[0].size())], R(flops), R(2), R(2), 0};
      if (name == "ibex-pair") r.o = {7, both[R(both.size())], R(flops), 0, 0, 0};
      if (name == "ibex-pair-inside") { static const V in = [&] { V v; for (int i = 0; i < flops; i++) if (!strstr(ff_name[i], "register_file")) v.push_back(i); return v; }(); r.o = {7, both[R(both.size())], in[R(in.size())], 0, 0, 0}; }  // the registers that both paths must share
      auto part = [&](Outer &o, int what, int copies, bool stuck) { const Rete &t = N_.of(what, 0); o = {stuck ? 9 : 8, stuck && R(2) ? 0 : R(length), what, 2 + R(t.nodes - 2), R(copies), R(2)}; };
      auto cells = [&](Outer &o, int kind) { const int bank = R(kind >= 27 ? 13 : 15), bit = R(kind == 25 ? 8 : bank > 12 ? 57 : 39); int row = kind == 28 ? R(13) : kind == 29 ? 1 + R(20) : R(256); while (kind == 28 && row == bank) row = R(13); o = {kind, R(length), bank, row, bit + 100 * R(2), R(2)}; };
      static const char *PART[4] = {"guardian", "counter", "channel", "deposit"}; static const int COPIES[4] = {3, 3, 3, 2}; for (int k = 0; k < 4; k++) for (int st : {0, 1}) if (name == std::string(PART[k]) + (st ? "-stuck" : "-once")) part(r.o, k, COPIES[k], st);
      static const char *CELL[10] = {"cell-once", "cell-stuck", "row", "column", "bank", "address", "lost-writes", "square", "two-banks", "scattered"}; for (int k = 0; k < 10; k++) if (name == CELL[k]) cells(r.o, 20 + k);
      if (name == "output-once" || name == "output-stuck") r.o = {name == "output-once" ? 5 : 6, R(length), R(2), R(OUT), R(43), R(2)};
      if (name == "bank-and-ibex") { flip(r); r.p = r.o; cells(r.o, R(2) ? 24 : 26); r.o.cycle = 0; r.o.a = R(13); }  // a bank already dead, and then a flip in a processor
      if (name == "guardian-and-ibex") { flip(r); r.p = r.o; part(r.o, 0, 3, true); r.o.cycle = 0; }
      if (name == "both") { flip(r); r.f[0] = {node(), 0, 2 + R(2)}; }  // a broken arbiter copy, not yet found, and then a flip in a processor
      if (name == "both-test") { flip(r); r.f[0] = {live[R(live.size())], 0, 2 + R(2)}; r.test = 1; }
      runs.push_back(r);
    }
    return runs; };
  auto tell = [&](const std::string &name, const std::vector<Run> &runs, const std::vector<Result> &res) {
    Tally t; long later = 0, replaced = 0, sound = 0; double extra = 0; for (auto &q : res) { t.add(q); if (q.end == 1 && !q.wrong && q.cycles > length) later++, extra += q.cycles - length; replaced += q.replaced; sound += q.needless; }
    printf("{\"program\": \"%s\", \"campaign\": \"%s\", \"runs\": %ld, \"right\": %ld, \"of them after a restart\": %ld, \"mean extra cycles\": %.0f, \"stopped\": %ld, \"never ends\": %ld, \"wrong\": %ld, \"copies replaced\": %ld, \"of them sound\": %ld, \"turned twice before\": %ld}\n", NAME, name.c_str(), t.runs, t.right, later, later ? extra / later : 0, t.stopped, t.hung, t.wrong, replaced, sound, Motore::twice.load());
    for (size_t i = 0, k = 0; i < runs.size() && k < 6; i++) if (res[i].wrong || res[i].end != 1) { k++; const Run &r = runs[i]; printf("# %d end %d wrong %d cycles %d | outside %d %d %d %d %d %d", int(i), res[i].end, res[i].wrong, res[i].cycles, r.o.kind, r.o.cycle, r.o.a, r.o.b, r.o.c, r.o.d); if (r.o.kind == 1 || r.o.kind == 2 || r.o.kind == 7) printf(" %s[%d]", ff_name[r.o.a], ff_bit[r.o.a]); if (r.f[0].node >= 0) printf(" | node %d %s dom %d cycle %d how %d", r.f[0].node, GROUP[n.group[r.f[0].node]], n.dom[r.f[0].node], r.f[0].cycle, r.f[0].how); printf("\n"); }
    fflush(stdout); };
  if (what == "one") {  // one run of a campaign told cycle by cycle: one NAME COUNT SEED NUMBER
    const auto runs = make(argv[2], atoi(argv[3]), atoi(argv[4])); Machine x(m); Result q; Run r = runs[atoi(argv[5])]; static_cast<Board *>(x.around.get())->say = true; x.run8(&r, 1, &q); printf("end %d wrong %d cycles %d\n", q.end, q.wrong, q.cycles); return 0; }
  if (what == "campaign") { const auto runs = make(argv[2], atoi(argv[3]), argc > 4 ? atoi(argv[4]) : 1); tell(argv[2], runs, go(m, runs)); }
  if (what == "cross") {  // runs for the second simulator, with what this one says
    std::vector<Run> runs; const int k = atoi(argv[2]); for (auto name : {"ibex-once", "ibex-stuck", "ibex-pair", "guardian-once", "guardian-stuck", "counter-stuck", "channel-stuck", "deposit-stuck", "cell-stuck", "bank", "two-banks", "arbiter-once", "both"}) { auto x = make(name, k, 99); runs.insert(runs.end(), x.begin(), x.end()); }
    std::vector<uint64_t> trace; const auto res = traced(m, runs, trace); FILE *f = fopen(argv[3], "w");
    for (size_t i = 0; i < runs.size(); i++) { const Run &r = runs[i]; const bool ff = r.o.kind == 1 || r.o.kind == 2 || r.o.kind == 7; fprintf(f, "%d %d %d %d %d %d %s %d %d %d %d %d %d %d %016llx\n", r.o.kind, r.o.cycle, r.o.a, r.o.b, r.o.c, r.o.d, ff ? ff_name[r.o.a] : "-", ff ? ff_bit[r.o.a] : 0, r.f[0].node, r.f[0].cycle, r.f[0].how, res[i].end, res[i].cycles, res[i].wrong, (unsigned long long)trace[i]); }
    fclose(f); printf("%zu runs written, main core %d of %d flip-flops\n", runs.size(), main_flops, flops);
  }
#else
  if (what == "cross") {  // the same runs again, with Ibex from its original source
    std::vector<Run> runs; std::vector<std::array<unsigned long long, 4>> said; FILE *f = fopen(argv[3], "r"); char name[600]; int bit; Run r; std::array<unsigned long long, 4> q; Board::names.clear();
    while (fscanf(f, "%d %d %d %d %d %d %599s %d %d %d %d %llu %llu %llu %llx", &r.o.kind, &r.o.cycle, &r.o.a, &r.o.b, &r.o.c, &r.o.d, name, &bit, &r.f[0].node, &r.f[0].cycle, &r.f[0].how, &q[0], &q[1], &q[2], &q[3]) == 15) {
      if (r.o.kind == 1 || r.o.kind == 2 || r.o.kind == 7) { r.o.a = Board::names.size(); Board::names.push_back({name, bit}); } runs.push_back(r); said.push_back(q); }
    fclose(f); const size_t part = atoi(argv[2]), parts = argc > 4 ? atoi(argv[4]) : 1; long same = 0, all = 0; Machine x(m);
    for (size_t i = part; i < runs.size(); i += parts) { Result s; x.run8(&runs[i], 1, &s); const uint64_t t = static_cast<Board *>(x.around.get())->lane[0].trace(); const bool ok = (unsigned long long)s.end == said[i][0] && (unsigned long long)s.cycles == said[i][1] && s.wrong == bool(said[i][2]) && t == said[i][3]; all++; same += ok; if (!ok) printf("run %zu differs\n", i); }
    printf("%s, original Ibex: %ld of %ld runs the same; circuits from their source: %ld steps compared, %ld different\n", NAME, same, all, shadow_steps, shadow_bad);
  }
#endif
}
