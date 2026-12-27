// Fault injection driver for the OpenTitan RV_PLIC.
//
// The same closed-loop firmware and peripheral model runs on two simulators:
//   CXXRTL     (Yosys, from the sv2v translation): campaigns
//   Verilator  (-DUSE_VERILATOR, from the original SystemVerilog): cross-check
//
//   driver list   REFRESH SEED            registers under u_dut (CXXRTL only)
//   driver events REFRESH SEED            fault-free run and interrupt schedule
//   driver run    REFRESH SEED [full] < "cycle register bit" lines
//
// With "full" every run goes to the end and prints a hash of all outputs in
// all cycles. Without it a run stops once it is back on the fault-free state.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Pins {  // inputs, then sampled outputs
  uint32_t req = 0, we = 0, addr = 0, wdata = 0, intr[7] = {};
  uint32_t gnt = 0, rvalid = 0, rdata = 0, err = 0, intg_err = 0;
  uint32_t irq = 0, irq_id = 0, msip = 0, alert_p = 0, alert_n = 0;
};

#ifdef USE_VERILATOR
// ---------------------------------------------------------------- Verilator
#include "Vot_harness.h"
#include "verilated.h"
#include "verilated_vpi.h"
struct Sim {
  VerilatedContext ctx;
  std::unique_ptr<Vot_harness> top;
  Sim() { reset_model(); }
  void reset_model() {
    if (top) top->final();
    top.reset();
    top.reset(new Vot_harness(&ctx));
  }
  void apply(const Pins &p, int rst) {
    top->rst_ni = rst; top->req_i = p.req; top->we_i = p.we;
    top->addr_i = p.addr; top->wdata_i = p.wdata;
    for (int i = 0; i < 7; i++) top->intr_i[i] = p.intr[i];
  }
  void low() { top->clk_i = 0; top->eval(); }
  void high() { top->clk_i = 1; top->eval(); }
  void sample(Pins &p) {
    p.gnt = top->gnt_o; p.rvalid = top->rvalid_o; p.rdata = top->rdata_o;
    p.err = top->err_o; p.intg_err = top->intg_err_o; p.irq = top->irq_o;
    p.irq_id = top->irq_id_o; p.msip = top->msip_o;
    p.alert_p = top->alert_p_o; p.alert_n = top->alert_n_o;
  }
  bool flip(const std::string &reg, int bit) {
    std::string n = "TOP.ot_harness." + reg;
    vpiHandle h = vpi_handle_by_name(const_cast<char *>(n.c_str()), nullptr);
    if (!h) return false;
    int size = vpi_get(vpiSize, h);
    if (bit >= size) return false;
    s_vpi_value v; v.format = vpiVectorVal;
    vpi_get_value(h, &v);
    std::vector<s_vpi_vecval> w((size + 31) / 32);
    for (size_t i = 0; i < w.size(); i++) { w[i].aval = v.value.vector[i].aval; w[i].bval = 0; }
    w[bit / 32].aval ^= 1u << (bit % 32);
    v.value.vector = w.data();
    vpi_put_value(h, &v, nullptr, vpiNoDelay);
    vpi_release_handle(h);
    return true;
  }
  static constexpr bool can_snapshot = false;
  typedef int State;
  State save() { return 0; }
  void load(const State &) {}
  void list() { fprintf(stderr, "list: use the CXXRTL build\n"); exit(2); }
};
double sc_time_stamp() { return 0; }
#else
// ------------------------------------------------------------------- CXXRTL
#include "ot_harness.cc"
struct Sim {
  std::unique_ptr<cxxrtl_design::p_ot__harness> top;
  cxxrtl::debug_items items;
  struct Reg { uint32_t *curr, *next; size_t width, lsb, words; std::string name; };
  std::vector<Reg> regs;                       // every flip-flop, harness included
  std::multimap<std::string, size_t> by_name;  // only those under u_dut
  uint32_t *pin[22];
  Sim() { reset_model(); }
  uint32_t *find(const char *n) { return items.table.at(n).at(0).curr; }
  void reset_model() {
    if (top) return;  // state is restored from snapshots
    top.reset(new cxxrtl_design::p_ot__harness);
    top->debug_info(items, "");
    const char *names[] = {"clk_i", "rst_ni", "req_i", "we_i", "addr_i", "wdata_i", "intr_i",
                           "gnt_o", "rvalid_o", "rdata_o", "err_o", "intg_err_o", "irq_o",
                           "irq_id_o", "msip_o", "alert_p_o", "alert_n_o"};
    for (int i = 0; i < 17; i++) pin[i] = find(names[i]);
    for (auto &it : items.table)
      for (auto &d : it.second) {
        if (d.type != cxxrtl::debug_item::WIRE || !(d.flags & cxxrtl::debug_item::DRIVEN_SYNC)) continue;
        std::string n = it.first;
        for (auto &c : n) if (c == ' ') c = '.';
        regs.push_back({d.curr, d.next, d.width, d.lsb_at, (d.width + 31) / 32, n});
        if (n.rfind("u_dut.", 0) == 0) by_name.emplace(n, regs.size() - 1);
      }
  }
  void apply(const Pins &p, int rst) {
    *pin[1] = rst; *pin[2] = p.req; *pin[3] = p.we; *pin[4] = p.addr; *pin[5] = p.wdata;
    for (int i = 0; i < 7; i++) pin[6][i] = p.intr[i];
  }
  void low() { *pin[0] = 0; top->step(); }
  void high() { *pin[0] = 1; top->step(); }
  void sample(Pins &p) {
    p.gnt = *pin[7]; p.rvalid = *pin[8]; p.rdata = *pin[9]; p.err = *pin[10];
    p.intg_err = *pin[11]; p.irq = *pin[12]; p.irq_id = *pin[13]; p.msip = *pin[14];
    p.alert_p = *pin[15]; p.alert_n = *pin[16];
  }
  bool flip(const std::string &reg, int bit) {
    auto r = by_name.equal_range(reg);
    for (auto i = r.first; i != r.second; ++i) {
      Reg &g = regs[i->second];
      if (bit < (int)g.lsb || bit >= (int)(g.lsb + g.width)) continue;
      int b = bit - g.lsb;
      g.curr[b / 32] ^= 1u << (b % 32);
      g.next[b / 32] = g.curr[b / 32];
      return true;
    }
    return false;
  }
  static constexpr bool can_snapshot = true;
  typedef std::vector<uint32_t> State;
  State save() {
    State s;
    for (auto &r : regs) s.insert(s.end(), r.curr, r.curr + r.words);
    return s;
  }
  void load(const State &s) {
    size_t k = 0;
    for (auto &r : regs) for (size_t i = 0; i < r.words; i++, k++) r.curr[i] = r.next[i] = s[k];
  }
  void list() {
    for (auto &e : by_name) printf("%s %zu %zu\n", e.first.c_str(), regs[e.second].lsb, regs[e.second].width);
  }
};
#endif

// ------------------------------------------------- firmware and peripherals
static const int NSRC = 222, NUSED = 32;
static const int TRAFFIC = 2500, QUIET = 3300, DRAIN = 1500, TIMEOUT = 64;
static const uint32_t PRIO = 0, IE = 0x2000, THR = 0x200000, CC = 0x200004, MSIP = 0x4000000;
enum { IDLE, ENTRY, CLAIM, HANDLE, SETTLE, COMPLETE, WRITE, HUNG };

struct Event { int cycle, src; };
struct Plan {
  std::vector<std::pair<uint32_t, uint32_t>> config;  // register writes at boot
  std::vector<Event> events;                          // interrupt requests
  int refresh;                                        // 1: firmware rewrites them when idle
};

static uint64_t rng_state;
static uint32_t rnd(uint32_t n) {  // splitmix64
  uint64_t z = (rng_state += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return (uint32_t)((z ^ (z >> 31)) >> 32) % n;
}

static Plan make_plan(int refresh, uint64_t seed) {
  Plan p; p.refresh = refresh; rng_state = seed;
  std::vector<int> ids;
  for (int i = 1; i < NSRC; i++) ids.push_back(i);
  for (int i = 0; i < NUSED; i++) std::swap(ids[i], ids[i + rnd(ids.size() - i)]);
  uint32_t ie[7] = {};
  for (int i = 0; i < NUSED; i++) {
    p.config.push_back({PRIO + 4 * ids[i], 1 + rnd(3)});
    ie[ids[i] / 32] |= 1u << (ids[i] % 32);
  }
  for (int i = 0; i < 7; i++) p.config.push_back({IE + 4 * i, ie[i]});
  p.config.push_back({THR, 0});
  for (int t = 20 + rnd(60); t < TRAFFIC; t += 20 + rnd(60)) {
    int burst = rnd(4) ? 1 : 3;
    for (int k = 0; k < burst; k++) p.events.push_back({t, ids[rnd(NUSED)]});
  }
  return p;
}

struct Host {  // plain data, so it can be copied and compared
  int st = WRITE, bus = 0, wait = 0, cfg = 0, boot = 1, id = 0, gap = 0;
  int start = -1, ev = 0, pending[NSRC] = {}, spurious = 0, served = 0;
  uint64_t order = 1469598103934665603ull;
  uint32_t we = 0, addr = 0, data = 0;
  int alarm = 0;
};

static void issue(Host &h, int we, uint32_t a, uint32_t d) { h.bus = 1; h.wait = 0; h.we = we; h.addr = a; h.data = d; }

// Firmware reaction to the outputs sampled in this cycle.
// Refreshing stops at QUIET so that every run ends idle and end states compare.
static void firmware(Host &h, const Plan &p, const Pins &o, int cycle) {
  if (o.alert_p || o.alert_p == o.alert_n || o.intg_err) h.alarm = 1;
  bool done = false; uint32_t rdata = 0;
  if (h.bus) {
    if (h.bus == 1 && o.gnt) h.bus = 2;
    else if (h.bus == 2 && o.rvalid) { done = true; rdata = o.rdata; h.bus = 0; if (o.err) h.alarm = 1; }
    if (h.bus && ++h.wait > TIMEOUT) { h.st = HUNG; h.bus = 0; return; }
  }
  switch (h.st) {
    case WRITE:
      if (h.boot && !h.bus && !done) { issue(h, 1, p.config[0].first, p.config[0].second); break; }
      if (!done) break;
      h.cfg = (h.cfg + 1) % p.config.size();
      if (h.boot && h.cfg) { issue(h, 1, p.config[h.cfg].first, p.config[h.cfg].second); break; }
      h.boot = 0; h.gap = 0; h.st = IDLE;
      break;
    case IDLE:
      if (o.msip) { h.spurious++; h.st = SETTLE; h.id = -1; h.gap = 0; }  // software interrupt nobody sent
      else if (o.irq) { h.st = ENTRY; h.gap = 0; }
      else if (p.refresh && cycle - h.start < QUIET && ++h.gap >= 8) { h.st = WRITE; issue(h, 1, p.config[h.cfg].first, p.config[h.cfg].second); }
      break;
    case ENTRY:
      if (++h.gap == 4) { h.st = CLAIM; issue(h, 0, CC, 0); }
      break;
    case CLAIM:
      if (!done) break;
      h.id = rdata; h.gap = 0;
      if (h.id == 0) h.st = IDLE;  // nothing pending: allowed by the PLIC specification
      else h.st = HANDLE;
      break;
    case HANDLE:
      if (++h.gap < 10) break;
      if (h.id > 0 && h.id < NSRC && h.pending[h.id]) {
        h.pending[h.id]--; h.served++;
        h.order = (h.order ^ h.id) * 1099511628211ull;
      } else h.spurious++;
      h.st = SETTLE; h.gap = 0;
      break;
    case SETTLE:  // let the lowered request cross the synchroniser
      if (++h.gap == 5) {
        h.st = COMPLETE;
        if (h.id < 0) issue(h, 1, MSIP, 0); else issue(h, 1, CC, h.id);
      }
      break;
    case COMPLETE:
      if (done) { h.st = IDLE; h.gap = 0; }
      break;
  }
}

struct Bench {
  Sim sim; Plan plan; Host host; int cycle = 0; uint64_t trace = 0;
  explicit Bench(const Plan &p) : plan(p) {}
  void boot() {
    Pins z; sim.reset_model();
    for (int i = 0; i < 4; i++) { sim.apply(z, 0); sim.low(); sim.high(); }
    host = Host(); cycle = 0; trace = 1469598103934665603ull;
  }
  void tick() {
    if (host.start >= 0)
      while (host.ev < (int)plan.events.size() && plan.events[host.ev].cycle <= cycle - host.start)
        host.pending[plan.events[host.ev++].src]++;
    Pins p;
    p.req = host.bus == 1; p.we = p.req && host.we;
    p.addr = p.req ? host.addr : 0; p.wdata = p.req && host.we ? host.data : 0;
    for (int i = 0; i < NSRC; i++) if (host.pending[i]) p.intr[i / 32] |= 1u << (i % 32);
    sim.apply(p, 1); sim.low(); sim.sample(p);
    for (uint32_t v : {p.gnt, p.rvalid, p.rdata, p.err, p.intg_err, p.irq, p.irq_id, p.msip, p.alert_p, p.alert_n})
      trace = (trace ^ v) * 1099511628211ull;
    firmware(host, plan, p, cycle);
    if (!host.boot && host.start < 0) host.start = cycle + 1;  // boot finished
    sim.high(); cycle++;
  }
  int lost() const { int n = plan.events.size() - host.ev; for (int v : host.pending) n += v; return n; }
};

static bool same(const Host &a, const Host &b) {
  return a.st == b.st && a.bus == b.bus && a.wait == b.wait && a.cfg == b.cfg && a.id == b.id && a.gap == b.gap &&
         a.ev == b.ev && !memcmp(a.pending, b.pending, sizeof a.pending) && a.we == b.we && a.addr == b.addr &&
         a.data == b.data && a.spurious == b.spurious && a.served == b.served && a.order == b.order;
}

int main(int argc, char **argv) {
  if (argc < 4) { fprintf(stderr, "usage: driver list|events|run REFRESH SEED [full]\n"); return 2; }
  std::string cmd = argv[1];
  bool full = argc > 4 && !strcmp(argv[4], "full");
  Bench b(make_plan(atoi(argv[2]), strtoull(argv[3], nullptr, 10)));
  if (cmd == "list") { b.sim.list(); return 0; }

  // Fault-free run
  b.boot();
  std::vector<Sim::State> states; std::vector<Host> hosts;
  int end = 1 << 30;
  while (b.cycle < end) {
    b.tick();
    if (Sim::can_snapshot) states.push_back(b.sim.save());
    hosts.push_back(b.host);
    if (b.host.start >= 0) end = b.host.start + TRAFFIC + DRAIN;
    if (b.cycle > 5000 && b.host.start < 0) { fprintf(stderr, "boot does not finish\n"); return 1; }
  }
  const Host gold = b.host; const uint64_t gold_trace = b.trace;
  const Sim::State gold_state = b.sim.save();
  if (gold.alarm || gold.spurious || b.lost() || gold.st == HUNG || !gold.served) {
    fprintf(stderr, "fault-free run is wrong: alarm %d spurious %d lost %d served %d state %d\n",
            gold.alarm, gold.spurious, b.lost(), gold.served, gold.st);
    return 1;
  }
  if (cmd == "events") {
    printf("start %d end %d traffic %d served %d trace %016llx\n", gold.start, end, TRAFFIC, gold.served,
           (unsigned long long)gold_trace);
    for (auto &c : b.plan.config) printf("config %x %x\n", c.first, c.second);
    for (auto &e : b.plan.events) printf("event %d %d\n", e.cycle + gold.start, e.src);
    return 0;
  }

  int cyc, bit; std::string reg;
  while (std::cin >> cyc >> reg >> bit) {  // the bit flips right after the clock edge that ends `cyc`
    if (Sim::can_snapshot && !full) {
      b.sim.load(states[cyc]); b.host = hosts[cyc]; b.cycle = cyc + 1;
    } else if (Sim::can_snapshot) {
      b.sim.load(states[0]); b.host = hosts[0]; b.boot();
      while (b.cycle <= cyc) b.tick();
    } else {
      b.boot();
      while (b.cycle <= cyc) b.tick();
    }
    if (!b.sim.flip(reg, bit)) { printf("%d %s %d unknown\n", cyc, reg.c_str(), bit); continue; }
    bool back = false;
    while (b.cycle < end) {
      b.tick();
      if (Sim::can_snapshot && !full && same(b.host, hosts[b.cycle - 1]) && b.sim.save() == states[b.cycle - 1]) {
        back = true; break;
      }
    }
    int lost = back ? 0 : b.lost();
    bool hung = !back && b.host.st == HUNG;
    bool fail = lost || b.host.spurious || hung;
    bool reorder = !fail && b.host.order != gold.order && !back;
    bool differs = !back && (Sim::can_snapshot ? b.sim.save() != gold_state : false);
    const char *kind = hung ? "hang" : lost ? "lost" : b.host.spurious ? "spurious" : reorder ? "reordered"
                       : differs ? "latent" : "masked";
    printf("%d %s %d %s %d", cyc, reg.c_str(), bit, kind, b.host.alarm);
    if (full) printf(" %016llx", (unsigned long long)b.trace);
    printf("\n");
  }
  return 0;
}
