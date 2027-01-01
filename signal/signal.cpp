// The signal program on Ibex, with one bit flip for each run. See RULE.md.
//
//   signal golden  IMAGE                                       the run without faults
//   signal run     IMAGE RUNS SEED THREADS FOLDER              RUNS for each part (main, shadow) and group (working, waiting)
//   signal restart IMAGE RUNS SEED THREADS FOLDER              the same faults; an alert restarts both processors
//   signal replay  IMAGE < "cycle register bit" lines          the same output, for given faults
//   signal replay-restart IMAGE < lines                         the same, with the restart
//
// Output, one line for each run: cycle register bit | letters of 180 seconds | alert cycle |
// second in which the watchdog acts, -1 never | wrong values shorter than a second (1 some, 2 both greens) | end ("same" if the whole processor is back on its path)
// | with the restart: how many restarts, 4 = gave up.
// Gates run 64 faults at once; with -DUSE_VERILATOR one at a time, from the original sources.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "sim-lanes.h"  // sim.h of arbitro-porte/ibex-vero, plus load and equals for one lane

static const uint32_t BASE = 0x00100000, WORDS = 2048, IO = 0x20000000;
static const int SECOND = 200, WARM = 90, PERIOD = 90, WATCH = 180, SECONDS = WARM + PERIOD + WATCH;
static const int STEP = 16;  // the path without faults is kept every 16 cycles

static uint64_t mix(uint64_t z) {  // splitmix64
  z += 0x9e3779b97f4a7c15ull;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}
static char letter(uint32_t v) {
  if (v & 8) return 'F';
  if ((v & 1) && (v & 6)) return 'X';
  return v & 1 ? 'M' : v & 2 ? 'S' : 'R';
}

struct Host {
  int irv = 0, ierr = 0, drv = 0, derr = 0;
  uint32_t ird = 0, drd = 0, lamps = 0;
  uint64_t memory = 0;
  bool operator==(const Host &o) const {
    return irv == o.irv && ierr == o.ierr && drv == o.drv && derr == o.derr && ird == o.ird && drd == o.drd &&
           lamps == o.lamps && memory == o.memory;
  }
};
static bool RESTART = false;
static const int RESET = 4, RED = 5, TRIES = 3;  // cycles, full seconds of red, restarts before giving up
struct Extra { int reset = 0, restarts = 0, red = -1, alert = -1, shorts = 0; char wrong = 0; bool beaten = false; std::string shown, beats; };

struct Bench {
  Sim sim;
  std::vector<Host> host; std::vector<Extra> extra; std::vector<std::vector<uint32_t>> ram;
  int lanes = 1, cycle = 0;  // cycle of lane 0
  std::vector<int> at;       // cycle of each lane
  const std::vector<uint32_t> *rom = nullptr;  // read-only copy of the program
  const std::string *truth = nullptr;  // letters without faults, by second
  bool worked = false;                 // lane 0 wrote its heartbeat in this cycle
  uint32_t get(int first, int n, int l) const {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)(sim.out[first + i] >> l & 1) << i;
    return v;
  }
  void start(const Host &h, const std::vector<uint32_t> &image, int n, int at) {
    lanes = n; cycle = at; this->at.assign(n, at); host.assign(n, h); ram.assign(n, image); extra.assign(n, Extra());
    memset(sim.in, 0, sizeof sim.in);
  }
  void boot(const std::vector<uint32_t> &image) {
    start(Host(), image, 1, 0);
    sim.restart();
    for (int i = 0; i < 4; i++) { sim.eval(0); sim.clock(0); }
  }
  uint32_t input(uint32_t a, int l, bool &err) const {
    uint32_t s = at[l] / SECOND;
    switch (a - IO) {
      case 0x10: return s;
      case 0x14: return 1 + mix(s) % 6;        // somebody always waits on the side street
      case 0x18: return mix(s + 1000) % 3 == 0;
      case 0x1c: return 1;
    }
    err = true; return 0;
  }
  void access(int l) {
    Host &h = host[l];
    bool ireq = sim.out[O_IREQ] >> l & 1, dreq = sim.out[O_DREQ] >> l & 1, we = sim.out[O_WE] >> l & 1;
    h.irv = ireq; h.drv = dreq; h.ierr = h.derr = 0; h.ird = h.drd = 0;
    if (ireq) { uint32_t i = (get(O_IADDR, 32, l) - BASE) / 4; if (i < WORDS) h.ird = ram[l][i]; else h.ierr = 1; }
    if (!dreq) return;
    uint32_t a = get(O_DADDR, 32, l) & ~3u, i = (a - BASE) / 4;
    if (!we) {
      if (i < WORDS) h.drd = ram[l][i]; else { bool e = false; h.drd = input(a, l, e); h.derr = e; }
      return;
    }
    uint32_t d = get(O_WDATA, 32, l), be = get(O_BE, 4, l), mask = 0;
    for (int b = 0; b < 4; b++) if (be >> b & 1) mask |= 0xffu << 8 * b;
    if (i < WORDS) {
      uint32_t old = ram[l][i], now = (old & ~mask) | (d & mask);
      ram[l][i] = now;
      h.memory ^= mix((uint64_t)i << 32 | old) ^ mix((uint64_t)i << 32 | now);
    } else if (a == IO) {
      h.lamps = ((h.lamps & ~mask) | (d & mask)) & 15;
      Extra &x = extra[l];
      if (truth) {  // a wrong value: does it stay until the end of the second?
        char c = letter(h.lamps);
        if (c != (*truth)[at[l] / SECOND] && c != (*truth)[at[l] / SECOND - 1]) x.wrong = c;
      }
    } else if (a == IO + 4) { extra[l].beaten = true; if (!l) worked = true; }
    else h.derr = 1;
  }
  void tick() {
    memset(sim.in, 0, sizeof sim.in); worked = false;
    W run = ~(W)0;  // bit l is 0 while lane l is in reset
    for (int l = 0; l < lanes; l++) {
      const Host &h = host[l]; W m = (W)1 << l;
      if (extra[l].reset) { run &= ~m; continue; }
      if (h.irv) sim.in[I_IRV] |= m;
      if (h.ierr) sim.in[I_IERR] |= m;
      if (h.drv) sim.in[I_DRV] |= m;
      if (h.derr) sim.in[I_DERR] |= m;
      for (uint32_t v = h.ird; v; v &= v - 1) sim.in[I_IRD + __builtin_ctz(v)] |= m;
      for (uint32_t v = h.drd; v; v &= v - 1) sim.in[I_DRD + __builtin_ctz(v)] |= m;
    }
    sim.eval(run & 1);  // only Verilator, with one lane, looks at it
    W alarm = sim.out[O_MINOR] | sim.out[O_INTERNAL] | sim.out[O_BUS];
    for (int l = 0; l < lanes; l++) {
      Extra &x = extra[l];
      if (x.reset) { x.reset--; continue; }
      if (alarm >> l & 1) {
        if (x.alert < 0) x.alert = at[l];
        if (RESTART && x.restarts <= TRIES && ++x.restarts <= TRIES) {
          x.reset = RESET; x.red = at[l] / SECOND + RED;
          host[l] = Host(); ram[l] = *rom;
          continue;
        }
      }
      access(l);
    }
    sim.clock(run); cycle++;
      for (int l = 0; l < lanes; l++) {
        if (++at[l] % SECOND) continue;
        Extra &x = extra[l];
        char c = x.restarts > TRIES ? 'F' : at[l] / SECOND - 1 <= x.red ? 'R' : letter(host[l].lamps);
        if (x.wrong && x.wrong != c) x.shorts |= x.wrong == 'X' ? 2 : 1;
        x.shown += c; x.beats += x.beaten ? '1' : '0';
        x.beaten = false; x.wrong = 0;
      }
  }
};

struct Flip { int cycle; std::string reg; int bit; };
struct Golden {
  std::string letters; std::vector<char> working;  // by cycle
  std::vector<Sim::State> state; std::vector<Host> host; std::vector<std::vector<uint32_t>> ram;  // every STEP cycles
};

static std::vector<uint32_t> load(const char *name) {
  std::vector<uint32_t> image(WORDS);
  FILE *f = fopen(name, "rb");
  if (!f || !fread(image.data(), 1, WORDS * 4, f)) { fprintf(stderr, "cannot load %s\n", name); exit(2); }
  fclose(f);
  return image;
}
static Golden golden(const std::vector<uint32_t> &image, bool keep) {
  Golden g; Bench b; b.boot(image);
  while (b.cycle < SECONDS * SECOND) {
    if (keep && b.cycle % STEP == 0) { g.state.push_back(b.sim.save()); g.host.push_back(b.host[0]); g.ram.push_back(b.ram[0]); g.ram.back().resize(WORDS); }
    b.tick();
    g.working.push_back(1);
    // The work ends with the heartbeat. What follows, up to the end of the second, is waiting.
    if (b.worked) g.working.back() = 2;
  }
  g.letters = b.extra[0].shown;
  if (b.extra[0].alert >= 0 || b.extra[0].beats.find('0') != std::string::npos) { fprintf(stderr, "the run without faults is wrong\n"); exit(1); }
  for (int s = 0; s < SECONDS; s++) {
    bool after = false;
    for (int c = s * SECOND; c < (s + 1) * SECOND; c++) { bool end = g.working[c] == 2; g.working[c] = !after; after |= end; }
  }
  return g;
}

// Every lane has its own cycle and takes the next fault as soon as it is free.
static void lanes(Bench &b, const Golden &g, const std::vector<uint32_t> &image, const std::vector<Flip> &x, std::atomic<size_t> &next, std::string *out) {
  b.start(Host(), image, LANES, 0); b.truth = &g.letters; b.rom = &image;
  std::vector<long> job(LANES, -1);
  auto fill = [&](int l) {
    size_t k = next.fetch_add(1);
    if (k >= x.size()) { job[l] = -1; return; }
    job[l] = k;
    int i = Sim::snapshots ? x[k].cycle / STEP : 0;
    if (Sim::snapshots) { b.sim.load(g.state[i], l); b.host[l] = g.host[i]; b.ram[l] = g.ram[i]; }
    else b.boot(image);
    b.at[l] = i * STEP;
    int from = b.at[l] / SECOND;
    Extra &e = b.extra[l]; e = Extra();
    e.shown = g.letters.substr(0, from); e.beats.assign(from, '1'); e.beaten = g.working[b.at[l]] == 0;
  };
  for (int l = 0; l < LANES; l++) fill(l);
  for (;;) {
    bool open = false;
    for (long j : job) open |= j >= 0;
    if (!open) return;
    b.tick();
    bool flips = false;  // the bit changes right after the clock edge that ends its cycle
    for (int l = 0; l < LANES; l++)
      if (job[l] >= 0 && x[job[l]].cycle == b.at[l] - 1) {
        flips = true;
        if (!b.sim.flip(x[job[l]].reg, x[job[l]].bit, l)) { fprintf(stderr, "unknown register %s\n", x[job[l]].reg.c_str()); exit(2); }
      }
    if (flips) b.sim.settle();
    for (int l = 0; l < LANES; l++) {
      if (job[l] < 0) { if (b.at[l] >= (SECONDS - 1) * SECOND) b.at[l] = SECOND; continue; }
      const Flip &f = x[job[l]]; int now = b.at[l], s = f.cycle / SECOND;
      if (now <= f.cycle) continue;
      const Extra &y = b.extra[l];
      bool same = Sim::snapshots && !y.reset && y.restarts <= TRIES && now / SECOND > y.red && now % STEP == 0 && now / STEP < (int)g.state.size() &&
                  b.host[l] == g.host[now / STEP] && b.sim.equals(g.state[now / STEP], l);
      if (!same && now < (s + WATCH) * SECOND) continue;
      Extra &e = b.extra[l];
      if (same) {  // the rest of the run is the one without faults
        e.shown += g.letters.substr(e.shown.size()); e.beats.resize(SECONDS, '1');
        if (e.wrong) e.shorts |= e.wrong == 'X' ? 2 : 1;
      }
      size_t silent = e.beats.find("000");
      char line[400];
      snprintf(line, sizeof line, "%d %s %d | %s | %d | %d | %d | %s\n", f.cycle, f.reg.c_str(), f.bit, e.shown.substr(s, WATCH).c_str(),
               e.alert, silent == std::string::npos || (int)silent + 3 >= s + WATCH ? -1 : (int)silent + 3, e.shorts, same ? "same" : "end");
      out[job[l]] = line;
      if (RESTART) { out[job[l]].pop_back(); out[job[l]] += " | " + std::to_string(e.restarts) + "\n"; }
      fill(l);
    }
  }
}
static std::vector<std::string> all(const Golden &g, const std::vector<uint32_t> &image, const std::vector<Flip> &x, int threads) {
  std::vector<std::string> out(x.size()); std::atomic<size_t> next{0};
  auto work = [&] { auto b = std::make_unique<Bench>(); lanes(*b, g, image, x, next, out.data()); };
  std::vector<std::thread> pool;
  for (int i = 1; i < threads; i++) pool.emplace_back(work);
  work();
  for (auto &t : pool) t.join();
  return out;
}

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: see the top of signal.cpp\n"); return 2; }
  std::string cmd = argv[1];
  if (cmd == "restart" || cmd == "replay-restart") { RESTART = true; cmd = cmd == "restart" ? "run" : "replay"; }
  std::vector<uint32_t> image = load(argv[2]);
  Golden g = golden(image, cmd != "golden" && Sim::snapshots);
  if (cmd == "golden") {
    int work = 0; for (char c : g.working) work += c;
    printf("%s\nworking %.1f cycles of %d in a second\n", g.letters.c_str(), (double)work / SECONDS, SECOND);
    return 0;
  }
  std::vector<Flip> x;
  if (cmd == "replay") {
    Flip f; while (std::cin >> f.cycle >> f.reg >> f.bit) x.push_back(f);
    for (auto &s : all(g, image, x, 1)) fputs(s.c_str(), stdout);
    return 0;
  }
  if (argc < 7) { fprintf(stderr, "usage: see the top of signal.cpp\n"); return 2; }
#ifndef USE_VERILATOR
  int runs = atoi(argv[3]), threads = atoi(argv[5]); uint64_t seed = strtoull(argv[4], nullptr, 10);
  std::vector<std::string> names;
  for (int shadow = 0; shadow < 2; shadow++) for (int group = 0; group < 2; group++) {
    std::vector<int> ffs, cycles;
    for (int i = shadow ? N_MAIN : 0; i < (shadow ? N_FF : N_MAIN); i++) if (!strncmp(ff_name[i], "u_dut.", 6)) ffs.push_back(i);
    // By name: the order of the netlist depends on the version of the tools.
    std::sort(ffs.begin(), ffs.end(), [](int a, int b) { int c = strcmp(ff_name[a], ff_name[b]); return c ? c < 0 : ff_bit[a] < ff_bit[b]; });
    for (int c = WARM * SECOND; c < (WARM + PERIOD) * SECOND; c++) if (g.working[c] == group) cycles.push_back(c);
    std::string name = std::string(shadow ? "shadow" : "main") + (group ? "-working" : "-waiting");
    printf("%s: %d register bits, %d cycles\n", name.c_str(), (int)ffs.size(), (int)cycles.size());
    names.push_back(name);
    for (int k = 0; k < runs; k++) {
      uint64_t r = mix(mix(seed * 4 + shadow * 2 + group) + k), q = mix(r);
      int i = ffs[r % ffs.size()];
      x.push_back({cycles[q % cycles.size()], ff_name[i], ff_bit[i]});
    }
  }
  std::vector<std::string> out = all(g, image, x, threads);
  for (size_t n = 0; n < names.size(); n++) {
    FILE *f = fopen((std::string(argv[6]) + "/" + names[n] + ".txt").c_str(), "wb");
    if (!f) { fprintf(stderr, "cannot write\n"); return 2; }
    for (int k = 0; k < runs; k++) fputs(out[n * runs + k].c_str(), f);
    fclose(f);
  }
#endif
  return 0;
}
