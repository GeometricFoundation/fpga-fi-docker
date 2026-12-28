// Fault injection driver for the Ibex processor with its lockstep shadow core.
//
// The same memory model and programs run on two simulators:
//   gates      (Yosys netlist turned into C++ by compile.py): campaigns, 64 faults at a time
//   Verilator  (-DUSE_VERILATOR, from the original SystemVerilog): cross-check
//
//   driver list   PROGRAM.bin            flip-flops under u_dut (gates only)
//   driver golden PROGRAM.bin            fault-free run and its results
//   driver run    PROGRAM.bin [full] < "cycle register bit" lines
//   driver multi  PROGRAM.bin [full] < "n cycle register bit cycle register bit ..." lines, cycles in order
//   driver resume PROGRAM.bin REACT HOLD COLD CODE GUARD TORUS COPIES golden|words|inputs|busy|arbiter|full|fast < "cycle register bit" lines
//
// "resume" adds a system that reacts to alerts, see reaction.h. In all others alerts are recorded but never acted on, so each run also shows what the
// fault would have done to a processor without lockstep.
// With "full" every run goes to its end and prints a hash of all outputs in
// all cycles. Without it a run stops as soon as its outcome is certain.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

typedef uint64_t W;  // one signal bit in up to 64 parallel runs ("lanes")
enum { I_IRV, I_IERR, I_IRD, I_DRV = I_IRD + 32, I_DERR, I_DRD, I_IFLIP = I_DRD + 32,
       I_DFLIP = I_IFLIP + 39, I_CORRECT = I_DFLIP + 39, N_IN };
enum { O_IREQ, O_DREQ, O_WE, O_MINOR, O_INTERNAL, O_BUS, O_BE, O_IADDR = O_BE + 4, O_DADDR = O_IADDR + 32,
       O_WDATA = O_DADDR + 32, N_OUT = O_WDATA + 32 };

#ifdef USE_VERILATOR
// ---------------------------------------------------------------- Verilator
#include "Vibex_harness.h"
#include "verilated.h"
#include "verilated_vpi.h"
static const int LANES = 1;
struct Sim {
  W in[N_IN] = {}, out[N_OUT] = {};
  VerilatedContext ctx;
  std::unique_ptr<Vibex_harness> top;
  static uint32_t word(const W *b) { uint32_t v = 0; for (int i = 0; i < 32; i++) v |= (uint32_t)(b[i] & 1) << i; return v; }
  static uint64_t wide(const W *b) { uint64_t v = 0; for (int i = 0; i < 39; i++) v |= (b[i] & 1) << i; return v; }
  static void bits(W *b, int n, uint32_t v) { for (int i = 0; i < n; i++) b[i] = v >> i & 1; }
  void restart() {
    if (top) top->final();
    top.reset();
    top.reset(new Vibex_harness(&ctx));
  }
  void eval(int rst) {
    top->rst_ni = rst;
    top->instr_rvalid_i = in[I_IRV] & 1; top->instr_err_i = in[I_IERR] & 1; top->instr_rdata_i = word(in + I_IRD);
    top->data_rvalid_i = in[I_DRV] & 1; top->data_err_i = in[I_DERR] & 1; top->data_rdata_i = word(in + I_DRD);
    top->instr_flip_i = wide(in + I_IFLIP); top->data_flip_i = wide(in + I_DFLIP); top->correct_i = in[I_CORRECT] & 1;
    top->clk_i = 0; top->eval();
    out[O_IREQ] = top->instr_req_o; out[O_DREQ] = top->data_req_o; out[O_WE] = top->data_we_o;
    out[O_MINOR] = top->alert_minor_o; out[O_INTERNAL] = top->alert_internal_o; out[O_BUS] = top->alert_bus_o;
    bits(out + O_BE, 4, top->data_be_o); bits(out + O_IADDR, 32, top->instr_addr_o);
    bits(out + O_DADDR, 32, top->data_addr_o); bits(out + O_WDATA, 32, top->data_wdata_o);
  }
  void clock(W) { top->clk_i = 1; top->eval(); }
  static vpiHandle find(std::string n) {
    vpiHandle h = vpi_handle_by_name(const_cast<char *>(n.c_str()), nullptr);
    size_t at = n.find(".genblk"), dot = at == std::string::npos ? at : n.find('.', at + 1);
    if (h || dot == std::string::npos) return h;
    return find(n.erase(at, dot - at));  // sv2v adds unnamed blocks of its own
  }
  bool flip(const std::string &reg, int bit, int, int value = -1) {  // or set it to value
    vpiHandle h = find("TOP.ibex_harness." + reg);
    if (!h) return false;
    if (vpi_get(vpiType, h) == vpiMemory) {  // sv2v joins the words of an array, word 0 on top
      int words = vpi_get(vpiSize, h);
      vpiHandle w = vpi_handle_by_index(h, 0);
      int width = w ? vpi_get(vpiSize, w) : 0;
      if (!w || bit >= words * width) return false;
      h = vpi_handle_by_index(h, words - 1 - bit / width);
      bit %= width;
    }
    int size = vpi_get(vpiSize, h);
    if (bit >= size) { vpi_release_handle(h); return false; }
    s_vpi_value v; v.format = vpiVectorVal;
    vpi_get_value(h, &v);
    std::vector<s_vpi_vecval> w((size + 31) / 32);
    for (size_t i = 0; i < w.size(); i++) { w[i].aval = v.value.vector[i].aval; w[i].bval = 0; }
    if ((int)(w[bit / 32].aval >> (bit % 32) & 1) != value) w[bit / 32].aval ^= 1u << (bit % 32);
    v.value.vector = w.data();
    vpi_put_value(h, &v, nullptr, vpiNoDelay);
    vpi_release_handle(h);
    return true;
  }
  void settle() {}
  static constexpr bool snapshots = false;
  typedef int State;
  State save() { return 0; }
  void load(const State &) {}
  W differs(const State &, bool) { return ~(W)0; }
  void list() { fprintf(stderr, "list: use the gate-level build\n"); exit(2); }
};
double sc_time_stamp() { return 0; }
#else
// -------------------------------------------------------------- gate netlist
// Generated by compile.py: N_FF, N_MAIN, ff_name, ff_bit, gates_eval, gates_clock, gates_reset
#include "gates.h"
static const int LANES = 64;
struct Sim {
  W in[N_IN] = {}, out[N_OUT] = {}, s[N_FF] = {};
  std::map<std::pair<std::string, int>, int> index;
  Sim() { for (int i = 0; i < N_FF; i++) if (!strncmp(ff_name[i], "u_dut.", 6)) index[{ff_name[i], ff_bit[i]}] = i; }
  void restart() { memset(s, 0, sizeof s); }
  void eval(int) { gates_eval(in, s, out); }
  void clock(W run) { gates_clock(in, s, run); }  // bit l is 0 while run l is in reset
  bool flip(const std::string &reg, int bit, int lane, int value = -1) {  // or set it to value
    auto i = index.find({reg, bit});
    if (i == index.end()) return false;
    if ((int)(s[i->second] >> lane & 1) != value) s[i->second] ^= (W)1 << lane;
    return true;
  }
  void settle() { gates_reset(s); }
  static constexpr bool snapshots = true;
  typedef std::vector<unsigned char> State;  // lane 0
  State save() { State v(N_FF); for (int i = 0; i < N_FF; i++) v[i] = s[i] & 1; return v; }
  void load(const State &v) { for (int i = 0; i < N_FF; i++) s[i] = -(W)v[i]; }
  W differs(const State &v, bool lockstep) {  // lanes whose main core, or lockstep block, is not in state v
    W d = 0;
    for (int i = lockstep ? N_MAIN : 0; i < (lockstep ? N_FF : N_MAIN); i++) d |= s[i] ^ -(W)v[i];
    return d;
  }
  void list() { for (auto &e : index) printf("%s %d\n", e.first.first.c_str(), e.first.second); }
};
#endif
// ------------------------------------------------------------ memory and runs
static const uint32_t BASE = 0x00100000, WORDS = 2048;  // 8 KiB
static const uint32_t OUTPUT = 0x20000000, FINISHED = 0x20000004, EXCEPTION = 0x20000008;
static const int DRAIN = 20;      // cycles after the end, for late alerts
static const int TIMEOUT = 3000;  // extra cycles before a run counts as hung
static const uint64_t FNV = 1099511628211ull, FNV0 = 1469598103934665603ull;
enum { RUNNING, EXITED, TRAPPED };

static uint64_t mix(uint64_t z) {  // splitmix64
  z += 0x9e3779b97f4a7c15ull;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}

struct Host {
  int irv = 0, ierr = 0, drv = 0, derr = 0;  // memory answers for the next cycle
  uint32_t ird = 0, drd = 0;
  int status = RUNNING, finish = -1;
  uint64_t outputs = FNV0, memory = 0;       // hashes: values written out, changes to the memory
  uint64_t store = 0;                        // store of this cycle, 0 if none
  int alarm = 0, alarm_at = -1, store_at = -1;
  uint64_t trace = FNV0;
};

static bool same(const Host &a, const Host &b) {  // everything the main core can still notice
  return a.irv == b.irv && a.ierr == b.ierr && a.drv == b.drv && a.derr == b.derr && a.ird == b.ird &&
         a.drd == b.drd && a.status == b.status && a.memory == b.memory;
}

struct Write { int cycle; uint32_t word, value; };

struct Bench {
  Sim sim;
  std::vector<Host> host; std::vector<std::vector<uint32_t>> ram;
  std::vector<uint32_t> written; std::vector<Write> log;  // fault-free run only
  int lanes = 1, cycle = 0; bool record = false;

  uint32_t get(int first, int n, int l) const {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)(sim.out[first + i] >> l & 1) << i;
    return v;
  }
  void start(const Host &h, const std::vector<uint32_t> &image, int n, int at) {  // n equal lanes
    lanes = n; cycle = at; host.assign(n, h); ram.assign(n, image);
    memset(sim.in, 0, sizeof sim.in);
  }
  void boot(const std::vector<uint32_t> &image) {
    start(Host(), image, 1, 0);
    sim.restart();
    for (int i = 0; i < 4; i++) { sim.eval(0); sim.clock(0); }
  }
  void access(int l) {
    Host &h = host[l];
    bool ireq = sim.out[O_IREQ] >> l & 1, dreq = sim.out[O_DREQ] >> l & 1, we = sim.out[O_WE] >> l & 1;
    h.irv = ireq; h.drv = dreq; h.ierr = h.derr = 0; h.ird = h.drd = 0; h.store = 0;
    if (ireq) {
      uint32_t i = (get(O_IADDR, 32, l) - BASE) / 4;
      if (i < WORDS) h.ird = ram[l][i]; else h.ierr = 1;
    }
    if (!dreq) return;
    uint32_t a = get(O_DADDR, 32, l), i = (a - BASE) / 4;
    if (!we) {
      if (i < WORDS) h.drd = ram[l][i]; else h.derr = 1;
      return;
    }
    uint32_t d = get(O_WDATA, 32, l), be = get(O_BE, 4, l), mask = 0;
    for (int b = 0; b < 4; b++) if (be >> b & 1) mask |= 0xffu << 8 * b;
    h.store = mix(mix((uint64_t)a << 32 | (d & mask)) ^ be) | 1;
    if (i < WORDS) {
      uint32_t old = ram[l][i], now = (old & ~mask) | (d & mask);
      ram[l][i] = now;
      h.memory ^= mix((uint64_t)i << 32 | old) ^ mix((uint64_t)i << 32 | now);
      if (record) log.push_back({cycle, i, now});
    } else if (h.status == RUNNING && (a == OUTPUT || a == FINISHED || a == EXCEPTION)) {
      h.outputs = (h.outputs ^ mix((uint64_t)a << 32 | (d & mask))) * FNV;
      if (record && a == OUTPUT) written.push_back(d);
      if (a != OUTPUT) { h.status = a == FINISHED ? EXITED : TRAPPED; h.finish = cycle; }
    } else if (a != OUTPUT && a != FINISHED && a != EXCEPTION) h.derr = 1;
  }
  void tick(bool trace) {
    memset(sim.in, 0, sizeof sim.in);
    for (int l = 0; l < lanes; l++) {
      const Host &h = host[l]; W m = (W)1 << l;
      if (h.irv) sim.in[I_IRV] |= m;
      if (h.ierr) sim.in[I_IERR] |= m;
      if (h.drv) sim.in[I_DRV] |= m;
      if (h.derr) sim.in[I_DERR] |= m;
      for (uint32_t v = h.ird; v; v &= v - 1) sim.in[I_IRD + __builtin_ctz(v)] |= m;
      for (uint32_t v = h.drd; v; v &= v - 1) sim.in[I_DRD + __builtin_ctz(v)] |= m;
    }
    sim.eval(1);
    for (int l = 0; l < lanes; l++) {
      Host &h = host[l];
      int alarm = get(O_MINOR, 3, l);  // 1 minor, 2 internal, 4 bus
      if (alarm && h.alarm_at < 0) h.alarm_at = cycle;
      h.alarm |= alarm;
      if (trace)
        for (uint32_t v : {get(0, O_IADDR, l), get(O_IADDR, 32, l), get(O_DADDR, 32, l), get(O_WDATA, 32, l)})
          h.trace = (h.trace ^ v) * FNV;
      access(l);
    }
    sim.clock(~(W)0); cycle++;
  }
};

struct Flip { int cycle; std::string reg; int bit; };
typedef std::vector<Flip> Fault;  // in order of cycle

#include "reaction.h"

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: see the top of driver.cpp\n"); return 2; }
  std::string cmd = argv[1];
  bool full = argc > 3 && !strcmp(argv[3], "full");
  Bench b;
  if (cmd == "list") { b.sim.list(); return 0; }
  std::vector<uint32_t> image(WORDS);
  FILE *f = fopen(argv[2], "rb");
  if (!f || !fread(image.data(), 1, WORDS * 4, f) || fgetc(f) != EOF) { fprintf(stderr, "cannot load %s\n", argv[2]); return 2; }
  fclose(f);

  if (cmd == "resume") {
    if (argc < 11) { fprintf(stderr, "usage: see the top of driver.cpp\n"); return 2; }
    std::string in = argv[2];
    std::ifstream list(in.replace(in.size() - 3, 3, "in"));  // only for programs with a twin path
    if (list) list >> largest;
    for (uint32_t x; list >> x;) inputs.push_back(x);
    return resume(image, {atoi(argv[3]) != 0, atoi(argv[4]), atoi(argv[5]), atoi(argv[6]), atoi(argv[7]), atoi(argv[8]) != 0, atoi(argv[9])}, argv[10]);
  }

  // Fault-free run. states[c] and hosts[c] hold the situation after cycle c.
  b.record = true;
  b.boot(image);
  std::vector<Sim::State> states; std::vector<Host> hosts;
  while (b.host[0].finish < 0 || b.cycle < b.host[0].finish + DRAIN) {
    b.tick(true);
    states.push_back(b.sim.save());
    hosts.push_back(b.host[0]);
    if (b.cycle > 100000) { fprintf(stderr, "the program does not finish\n"); return 1; }
  }
  b.record = false;
  const Host gold = b.host[0];
  const int end = b.cycle;
  if (gold.status != EXITED || gold.alarm) {
    fprintf(stderr, "fault-free run is wrong: status %d alarm %d\n", gold.status, gold.alarm);
    return 1;
  }
  if (cmd == "golden") {
    printf("cycles %d stores %d trace %016llx\n", gold.finish, (int)b.log.size(), (unsigned long long)gold.trace);
    for (uint32_t v : b.written) printf("%u\n", v);
    return 0;
  }

  std::vector<Fault> faults;
  for (int n = 1; cmd != "multi" || std::cin >> n;) {
    Fault f(std::max(n, 1));
    for (auto &x : f) std::cin >> x.cycle >> x.reg >> x.bit;
    if (!std::cin) break;
    for (size_t i = 0; i < f.size(); i++)
      if (f[i].cycle < (i ? f[i - 1].cycle : 0) || f[i].cycle >= gold.finish) { fprintf(stderr, "cycle out of range\n"); return 2; }
    faults.push_back(f);
  }
  for (size_t at = 0; at < faults.size(); at += LANES) {
    // The bit flips right after the clock edge that ends its cycle.
    int n = std::min<size_t>(LANES, faults.size() - at);
    const Fault *x = &faults[at];
    int first = end;
    for (int l = 0; l < n; l++) first = std::min(first, x[l][0].cycle);
    if (Sim::snapshots) {
      std::vector<uint32_t> now = image;
      for (auto &w : b.log) { if (w.cycle > first) break; now[w.word] = w.value; }
      b.sim.load(states[first]); b.start(hosts[first], now, n, first + 1);
    } else {
      b.boot(image);
      while (b.cycle <= first) b.tick(true);
    }
    // same_main: the main core is back on the fault-free path, so its results are settled.
    std::vector<char> flipped(n), known(n, 1), done(n), same_main(n), same_all(n);
    std::vector<uint64_t> ends(n);
    std::vector<size_t> next(n);
    int open = n;
    while (open) {
      bool flips = false;
      for (int l = 0; l < n; l++)
        for (; next[l] < x[l].size() && x[l][next[l]].cycle == b.cycle - 1; next[l]++) {
          const Flip &p = x[l][next[l]];
          flips = true;
          known[l] = b.sim.flip(p.reg, p.bit, l) && known[l];
          flipped[l] = next[l] + 1 == x[l].size();  // the outcome is judged after the last flip
        }
      if (flips) b.sim.settle();
      if (Sim::snapshots && !full && b.cycle <= end) {
        W main = b.sim.differs(states[b.cycle - 1], false), shadow = b.sim.differs(states[b.cycle - 1], true);
        for (int l = 0; l < n; l++) {
          if (!flipped[l] || done[l]) continue;
          if (!(main >> l & 1) && same(b.host[l], hosts[b.cycle - 1])) {
            same_main[l] = 1;
            same_all[l] = !(shadow >> l & 1);
            if (same_all[l] || b.host[l].alarm) { done[l] = 1; open--; }
          }
        }
      }
      for (int l = 0; l < n; l++) {
        const Host &h = b.host[l];
        if (done[l] || !flipped[l]) continue;
        if (h.finish >= 0 ? b.cycle >= h.finish + DRAIN : b.cycle >= end + TIMEOUT) {
          done[l] = 1; open--;
          if (Sim::snapshots && full && b.cycle == end)
            same_all[l] = !((b.sim.differs(states[end - 1], false) | b.sim.differs(states[end - 1], true)) >> l & 1) &&
                          same(h, hosts[end - 1]);
          ends[l] = h.trace;
        }
      }
      if (!open) break;
      b.tick(full || !Sim::snapshots);
      for (int l = 0; l < n; l++) {
        Host &h = b.host[l];
        uint64_t expected = b.cycle <= end ? hosts[b.cycle - 1].store : 0;
        if (h.store_at < 0 && h.store != expected) h.store_at = b.cycle - 1;
      }
    }
    for (int l = 0; l < n; l++) {
      const Host &h = b.host[l];
      if (!known[l]) { printf("unknown\n"); continue; }
      const char *kind;
      if (same_main[l]) kind = h.outputs != hosts[std::min(b.cycle, end) - 1].outputs ? "wrong" : same_all[l] ? "masked" : "latent";
      else if (h.status == TRAPPED) kind = "trap";
      else if (h.status == RUNNING) kind = "hang";
      else kind = h.outputs != gold.outputs ? "wrong" : same_all[l] ? "masked" : "latent";
      // Outcome, alert bits, cycles from the first flip to the first alert and to the first different store.
      printf("%s %d %d %d %016llx\n", kind, h.alarm, h.alarm_at < 0 ? -1 : h.alarm_at - x[l][0].cycle,
             h.store_at < 0 ? -1 : h.store_at - x[l][0].cycle, (unsigned long long)ends[l]);
    }
  }
  return 0;
}
