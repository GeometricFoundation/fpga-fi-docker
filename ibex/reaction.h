// A system that reacts to alerts, included by driver.cpp.
//
// Stores reach the memory and the outside world only if no alert comes within
// "hold" cycles; until then only the processor itself sees them. An alert drops
// the waiting stores and resets the processor, which starts again with the
// memory as it is (cold 0), with the memory reloaded (1), or with the memory
// restored from a backup (3). The backup is a second memory of the same size. It
// starts as a copy of the program image, and a program renews it at the start of
// each stage by writing to CHECKPOINT. The memory is checked while it is copied:
// a word that cannot be trusted counts as an alert, and the old backup stays.
//
// Faults can also hit the memory: "register" is then ram:WORD:MASK, the wrong
// bits of a stored word in hexadecimal, and "bit" is not used; ram+backup:WORD:MASK
// hits the same word in the backup too. Code 0 is a memory
// without check bits; with 1 every word is stored with its 7 check bits (32 to
// 38), which Ibex checks; with 2 the memory also corrects single errors.
static const uint32_t PORT = 0x20000100, PORTS = 64;  // numbered outputs of the programs with checkpoints
static const uint32_t CHECKPOINT = 0x2000000C;
static const int RESET = 4, MAX_RESTARTS = 3, EVERY = 64;
struct Reaction { bool react; int hold, cold, code; };
struct Waiting { int cycle; uint32_t address, value, be, old; uint64_t old_bad; };

static uint64_t covers(uint32_t be) {  // stored bits that a store writes anew
  uint64_t m = be == 15 ? 0x7full << 32 : 0;
  for (int b = 0; b < 4; b++) if (be >> b & 1) m |= 0xffull << 8 * b;
  return m;
}

struct Unit {  // one processor with its memory
  int irv = 0, ierr = 0, drv = 0, derr = 0; uint32_t ird = 0, drd = 0;  // memory answers for the next cycle
  uint64_t iflip = 0, dflip = 0;                    // wrong bits in them
  int reset = 0, restarts = 0, finish = -1;
  bool escaped = false;  // a wrong value reached the outside world
  std::map<uint32_t, uint64_t> bad;                 // wrong bits in the memory; ram holds what should be there
  std::vector<uint32_t> backup; std::map<uint32_t, uint64_t> backup_bad;
  std::vector<uint32_t> ram, port = std::vector<uint32_t>(PORTS); uint64_t written = 0;
  std::vector<Waiting> waiting;
  uint64_t trace = FNV0;
  void quiet() { irv = ierr = drv = derr = 0; ird = drd = 0; iflip = dflip = 0; }
  bool same(const Unit &o) const {
    return irv == o.irv && ierr == o.ierr && drv == o.drv && derr == o.derr && ird == o.ird && drd == o.drd && !iflip && !dflip &&
           !restarts && !reset && !escaped && finish == o.finish && waiting.empty() && o.waiting.empty() &&
           written == o.written && port == o.port && ram == o.ram;
  }
};

struct Plant {
  Sim sim; Reaction how; const std::vector<uint32_t> &image;
  std::vector<Unit> unit; int cycle = 0;
  std::map<uint32_t, int> read;  // last cycle in which the fault-free run reads or fetches each word
  const Unit *gold = nullptr;  // end of the fault-free run
  Plant(Reaction h, const std::vector<uint32_t> &i) : how(h), image(i) {}

  void boot() {
    Unit u; u.ram = u.backup = image; unit.assign(1, u); cycle = 0;
    memset(sim.in, 0, sizeof sim.in);
    sim.restart();
    for (int i = 0; i < RESET; i++) { sim.eval(0); sim.clock(0); }
  }
  void deliver(Unit &u, const Waiting &w) {
    if (w.address == FINISHED) { u.finish = cycle; return; }
    uint32_t i = (w.address - PORT) / 4;
    if (i >= PORTS) return;
    if (gold && (w.be != 15 || !(gold->written >> i & 1) || gold->port[i] != w.value)) u.escaped = true;
    u.port[i] = w.value; u.written |= 1ull << i;
  }
  void fetch(const Unit &u, uint32_t i, uint32_t &value, uint64_t &flip) {
    if (!gold) read[i] = cycle;
    auto b = u.bad.find(i);
    uint64_t wrong = b == u.bad.end() ? 0 : b->second;
    value = how.code ? u.ram[i] : u.ram[i] ^ (uint32_t)wrong;
    flip = how.code ? wrong : 0;
  }
  void set_bad(Unit &u, uint32_t i, uint64_t v) { if (v) u.bad[i] = v; else u.bad.erase(i); }
  bool upset(Unit &u, const std::string &reg) {  // a fault in the memory
    unsigned i; unsigned long long m;
    bool both = !reg.compare(0, 11, "ram+backup:");
    if (sscanf(reg.c_str() + (both ? 11 : 4), "%u:%llx", &i, &m) != 2 || i >= WORDS || !m || m >> (how.code ? 39 : 32)) return false;
    if (both) u.backup_bad[i] ^= m;
    for (auto &w : u.waiting)  // stores that are still on their way will overwrite it
      if (w.address >= BASE && (w.address - BASE) / 4 == i) { w.old_bad ^= m; m &= ~covers(w.be); }
    auto b = u.bad.find(i);
    set_bad(u, i, (b == u.bad.end() ? 0 : b->second) ^ m);
    return true;
  }
  bool trusted(std::map<uint32_t, uint64_t> &bad) const {  // the check while a memory is copied
    if (!how.code) return true;  // nothing to check: wrong bits are copied too
    for (auto &b : bad) if (how.code == 1 || (b.second & (b.second - 1))) return false;
    bad.clear();  // single errors are corrected in the copy
    return true;
  }
  bool save(Unit &u, size_t n) {  // at waiting store n; the later ones are not part of the backup
    std::vector<uint32_t> ram = u.ram; std::map<uint32_t, uint64_t> bad = u.bad;
    for (size_t k = u.waiting.size(); --k > n;) {
      uint32_t w = (u.waiting[k].address - BASE) / 4;
      if (w < WORDS) { ram[w] = u.waiting[k].old; bad[w] = u.waiting[k].old_bad; if (!bad[w]) bad.erase(w); }
    }
    if (!trusted(bad)) return false;
    u.backup = ram; u.backup_bad = bad;
    return true;
  }
  bool harmless(const Unit &u) const {  // no wrong bit will be read, as long as the run stays fault-free
    if (how.cold == 3 && how.code) return u.bad.empty();  // the next checkpoint reads every word
    for (auto &b : u.bad) { auto r = read.find(b.first); if (r != read.end() && r->second >= cycle) return false; }
    return true;
  }
  uint32_t get(int first, int n, size_t l) const {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)(sim.out[first + i] >> l & 1) << i;
    return v;
  }
  void access(Unit &u, size_t l) {
    if (get(O_IREQ, 1, l)) {
      uint32_t i = (get(O_IADDR, 32, l) - BASE) / 4;
      u.irv = 1;
      if (i < WORDS) fetch(u, i, u.ird, u.iflip); else u.ierr = 1;
    }
    if (!get(O_DREQ, 1, l)) return;
    uint32_t a = get(O_DADDR, 32, l), i = (a - BASE) / 4;
    u.drv = 1;
    if (!get(O_WE, 1, l)) {
      if (i < WORDS) fetch(u, i, u.drd, u.dflip); else u.derr = 1;
      return;
    }
    uint32_t d = get(O_WDATA, 32, l), be = get(O_BE, 4, l), mask = 0;
    for (int b = 0; b < 4; b++) if (be >> b & 1) mask |= 0xffu << 8 * b;
    if (i < WORDS) {
      auto b = u.bad.find(i);
      uint64_t wrong = b == u.bad.end() ? 0 : b->second;
      u.waiting.push_back({cycle, a, d, be, u.ram[i], wrong});
      if (wrong) set_bad(u, i, wrong & ~covers(be));
      u.ram[i] = (u.ram[i] & ~mask) | (d & mask);
    } else if (a == FINISHED || a == EXCEPTION || a == CHECKPOINT || (a - PORT) / 4 < PORTS) {
      u.waiting.push_back({cycle, a, d, be, 0, 0});
    } else u.derr = 1;
  }
  void restart(Unit &u) {
    for (size_t i = u.waiting.size(); i--;) {
      uint32_t w = (u.waiting[i].address - BASE) / 4;
      if (w < WORDS) { u.ram[w] = u.waiting[i].old; set_bad(u, w, u.waiting[i].old_bad); }
    }
    u.waiting.clear();
    if (how.cold == 3 && trusted(u.backup_bad)) {
      u.ram = u.backup; u.bad = u.backup_bad;
    } else if (how.cold) {  // a damaged backup is not used: back to the program image
      u.ram = u.backup = image; u.bad.clear(); u.backup_bad.clear();
    }
    u.restarts++; u.reset = RESET;
  }
  void step() {
    W run = ~(W)0;
    memset(sim.in, 0, sizeof sim.in);
    for (size_t l = 0; l < unit.size(); l++) {
      const Unit &u = unit[l]; W m = (W)1 << l;
      if (u.reset) run &= ~m;
      if (u.irv) sim.in[I_IRV] |= m;
      if (u.ierr) sim.in[I_IERR] |= m;
      if (u.drv) sim.in[I_DRV] |= m;
      if (u.derr) sim.in[I_DERR] |= m;
      for (uint32_t v = u.ird; v; v &= v - 1) sim.in[I_IRD + __builtin_ctz(v)] |= m;
      for (uint32_t v = u.drd; v; v &= v - 1) sim.in[I_DRD + __builtin_ctz(v)] |= m;
      for (uint64_t v = u.iflip; v; v &= v - 1) sim.in[I_IFLIP + __builtin_ctzll(v)] |= m;
      for (uint64_t v = u.dflip; v; v &= v - 1) sim.in[I_DFLIP + __builtin_ctzll(v)] |= m;
    }
    if (how.code == 2) sim.in[I_CORRECT] = ~(W)0;
    sim.eval(run & 1);
    for (size_t l = 0; l < unit.size(); l++) {
      Unit &u = unit[l];
      u.quiet();
      if (u.finish >= 0) continue;
      if (u.reset) { u.reset--; continue; }
      for (uint32_t v : {get(0, O_IADDR, l), get(O_IADDR, 32, l), get(O_DADDR, 32, l), get(O_WDATA, 32, l)})
        u.trace = (u.trace ^ v) * FNV;
      if (how.react && get(O_MINOR, 3, l)) { restart(u); continue; }
      access(u, l);
      size_t n = 0; bool good = true;
      while (good && n < u.waiting.size() && u.waiting[n].cycle <= cycle - how.hold && u.finish < 0) {
        if (how.cold == 3 && u.waiting[n].address == CHECKPOINT) good = save(u, n);
        deliver(u, u.waiting[n++]);
      }
      u.waiting.erase(u.waiting.begin(), u.waiting.begin() + n);
      if (!good) { restart(u); u.quiet(); }
    }
    sim.clock(run); cycle++;
  }
};

static int resume(const std::vector<uint32_t> &image, Reaction how, const std::string &mode) {
  const bool full = mode == "full";
  Plant y(how, image);
  std::vector<Sim::State> states; std::vector<Unit> units;  // of the fault-free run, every EVERY cycles
  y.boot();
  while (y.unit[0].finish < 0) {
    if (y.cycle % EVERY == 0) { states.push_back(y.sim.save()); units.push_back(y.unit[0]); }
    y.step();
    if (y.cycle > 100000 || y.unit[0].restarts) { fprintf(stderr, "the fault-free program does not finish\n"); return 1; }
  }
  const Unit gold = y.unit[0];
  if (mode == "words") {
    for (auto &w : y.read) printf("%u %d\n", w.first, w.second);
    return 0;
  }
  if (mode == "golden") {
    printf("cycles %d trace %016llx\n", gold.finish, (unsigned long long)gold.trace);
    for (uint32_t i = 0; i < PORTS; i++) if (gold.written >> i & 1) printf("%u\n", gold.port[i]);
    return 0;
  }
  y.gold = &gold;
  std::vector<Flip> faults;
  for (Flip x; std::cin >> x.cycle >> x.reg >> x.bit;) {
    if (x.cycle < 0 || x.cycle >= gold.finish) { fprintf(stderr, "cycle out of range\n"); return 2; }
    faults.push_back(x);
  }
  for (size_t at = 0; at < faults.size(); at += LANES) {
    int n = std::min<size_t>(LANES, faults.size() - at);
    const Flip *x = &faults[at];
    if (Sim::snapshots) {
      int first = x[0].cycle;
      for (int l = 0; l < n; l++) first = std::min(first, x[l].cycle);
      size_t k = std::min<size_t>((first + 1) / EVERY, states.size() - 1);
      y.sim.load(states[k]); y.unit.assign(n, units[k]); y.cycle = k * EVERY;
    } else y.boot();
    std::vector<std::string> end(n); std::vector<char> flipped(n);
    for (int open = n; open;) {
      bool flips = false;
      for (int l = 0; l < n; l++)
        if (!flipped[l] && x[l].cycle == y.cycle - 1) {
          flipped[l] = flips = true;
          bool memory = !x[l].reg.compare(0, 3, "ram");
          if (!(memory ? y.upset(y.unit[l], x[l].reg) : y.sim.flip(x[l].reg, x[l].bit, l))) { end[l] = "unknown"; open--; }
        }
      if (flips) y.sim.settle();
      size_t k = y.cycle / EVERY;
      W other = ~(W)0;  // lanes not back on the fault-free path
      if (Sim::snapshots && !full && y.cycle % EVERY == 0 && k < states.size())
        other = y.sim.differs(states[k], false) | y.sim.differs(states[k], true);
      for (int l = 0; l < n; l++) {
        const Unit &u = y.unit[l];
        if (!flipped[l] || !end[l].empty()) continue;
        if (u.finish >= 0) end[l] = "done";
        else if (!(other >> l & 1) && u.same(units[k]) && y.harmless(u)) end[l] = "same";
        else if (u.restarts > MAX_RESTARTS) end[l] = "gave-up";
        else if (y.cycle > (gold.finish + RESET) * (1 + u.restarts) + TIMEOUT) end[l] = "hang";
        else continue;
        open--;
      }
      if (open) y.step();
    }
    // End, restarts, wrong value sent out, all final outputs right, extra cycles, trace.
    for (int l = 0; l < n; l++) {
      const Unit &u = y.unit[l];
      if (end[l] == "unknown") { printf("unknown\n"); continue; }
      bool same = end[l] == "same", done = same || end[l] == "done";
      bool right = same || (done && u.written == gold.written && u.port == gold.port);
      printf("%s %d %d %d %d %016llx\n", done ? "done" : end[l].c_str(), u.restarts, u.escaped, right,
             end[l] == "done" ? u.finish - gold.finish : 0, (unsigned long long)u.trace);
    }
  }
  return 0;
}
