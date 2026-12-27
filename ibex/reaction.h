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
// If two restarts from one backup do not help, the image is loaded again.
//
// Guard 1 adds a watchdog, for stages that take too long, and restarts after an
// exception. Guard 2 adds the comparison for programs with a twin path (paths.c),
// which the paths themselves never do: a value leaves only if both report it, a
// backup is made only if they agree on the whole stage, and none can be skipped.
// Guard 3 trusts even less: results leave only once the whole stage is agreed on
// and saved, the processor is reset after every turn of a path, so that nothing
// left in it can reach the other path, and the backup before the last is kept too.
//
// Programs with a twin path read their inputs from the system, each path at an
// address of its own; the twin gets them inverted. Up to guard 3 both get what one
// source says. With guard 4 two sources send every value with check bits. Outside
// the processor both are checked and compared; if they differ they are asked again,
// up to ASKS times, and then the system stops without any result. One path gets the
// values of one source, the twin those of the other, and both must send back what
// they have stored: the first stage ends only if it is what was confirmed.
// Guard 5 has three sources that send the same value in different forms: as it is,
// rotated, and with the bits in reverse order. A value with wrong check bits, above
// the largest one allowed or from an old record is thrown away. The others must be
// two at least and all the same: two sources never outvote a third.
//
// "register" can be two names joined by +, the second flipped one cycle later.
// Faults can also hit the memory: "register" is then ram:WORD:MASK, the wrong
// bits of a stored word in hexadecimal, and "bit" is not used; ram+backup:WORD:MASK
// hits the same word in the backup too.
// source:WHO:WORD:MASK:VALID:TIMES:WIRE:OLD is a wrong input, the first TIMES times.
// WHO has a bit for each source that sends it, MASK is what is wrong in the value,
// or with WIRE in what is sent; with VALID the check bits fit it, and with OLD it
// comes with the number of an old record.
// buffer:PATH:WORD:MASK hits a confirmed input on its way to one path.
//
// Code 0 is a memory without check bits; with 1 every word is stored with its 7 check bits (32 to
// 38), which Ibex checks; with 2 the memory also corrects single errors.
static const uint32_t PORT = 0x20000100, PORTS = 64;  // numbered outputs of the programs with checkpoints
static const uint32_t MIRROR = 0x20000800, LATCHES = 256, CHECKPOINT = 0x2000000C,
                      STAGE = 0x20000010, MIRROR_STAGE = 0x20000014, INPUT = 0x20001000, MIRROR_INPUT = 0x20001400;
static const int ASKS = 3;
static std::vector<uint32_t> inputs;  // what the sources send, and the largest value allowed, from PROGRAM.in
static uint32_t largest = ~0u;
static const int RESET = 4, MAX_RESTARTS = 3, EVERY = 64;
struct Reaction { bool react; int hold, cold, code, guard; };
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
  uint32_t stage = 0, first = 0;                    // stage of the backup, stage reached by the first path
  int since = 0, tries = 0;                         // start of this stage, restarts from this backup
  std::map<uint32_t, uint32_t> latch;               // values that wait for the twin path
  std::map<uint32_t, uint32_t> agreed;              // guard 3: values that wait for the end of the stage
  std::vector<uint32_t> older; std::map<uint32_t, uint64_t> older_bad;  // guard 3: the backup before
  bool renew = false;                               // guard 3: a path has ended its turn
  bool given = false, refused = false; int asked = 0;  // the inputs are here; they could not be confirmed
  struct { unsigned who = 0; uint32_t word = 0, mask = 0; bool valid = false; int times = 0; bool wire = false, old = false; } source;
  uint32_t wrong[2] = {0, 0};                       // wrong bits of that word, as given to each path
  struct { int path = 0; uint32_t word = 0; uint64_t mask = 0; } buffer;  // wrong bits on the way to one path
  bool escaped = false;  // a wrong value reached the outside world
  std::map<uint32_t, uint64_t> bad;                 // wrong bits in the memory; ram holds what should be there
  std::vector<uint32_t> backup; std::map<uint32_t, uint64_t> backup_bad;
  std::vector<uint32_t> ram, port = std::vector<uint32_t>(PORTS); uint64_t written = 0;
  std::vector<Waiting> waiting;
  uint64_t trace = FNV0;
  void quiet() { irv = ierr = drv = derr = 0; ird = drd = 0; iflip = dflip = 0; }
  bool same(const Unit &o) const {
    return irv == o.irv && ierr == o.ierr && drv == o.drv && derr == o.derr && ird == o.ird && drd == o.drd && !iflip && !dflip &&
           !restarts && reset == o.reset && !escaped && finish == o.finish && waiting.empty() && o.waiting.empty() &&
           written == o.written && port == o.port && ram == o.ram && latch == o.latch && agreed == o.agreed &&
           stage == o.stage && first == o.first && since == o.since;
  }
};

struct Plant {
  Sim sim; Reaction how; const std::vector<uint32_t> &image;
  std::vector<Unit> unit; int cycle = 0;
  std::map<uint32_t, int> read;  // last cycle in which the fault-free run reads or fetches each word
  int longest = 0;               // longest stage of the fault-free run
  int last_input = -1;           // last cycle in which it reads an input
  const Unit *gold = nullptr;    // end of the fault-free run
  Plant(Reaction h, const std::vector<uint32_t> &i) : how(h), image(i) {}

  void boot() {
    Unit u; u.ram = u.backup = image; unit.assign(1, u); cycle = 0;
    memset(sim.in, 0, sizeof sim.in);
    sim.restart();
    for (int i = 0; i < RESET; i++) { sim.eval(0); sim.clock(0); }
  }
  void next_stage(Unit &u) { if (!gold) longest = std::max(longest, cycle - u.since); u.since = cycle; }
  bool deliver(Unit &u, size_t n) {  // waiting store n leaves; false if the system finds an error
    const Waiting &w = u.waiting[n];
    uint32_t i = (w.address - PORT) / 4;
    if (w.address == EXCEPTION) return !how.guard;
    if (w.address == STAGE) { u.first = w.value; u.renew = how.guard >= 3; return true; }
    if (w.address == CHECKPOINT || w.address == MIRROR_STAGE) {
      if (how.guard >= 2 && (~w.value != u.stage + 1 || u.first != u.stage + 1 || !u.latch.empty())) return false;
      if (how.cold != 3) return true;
      std::vector<uint32_t> last = u.backup; std::map<uint32_t, uint64_t> last_bad = u.backup_bad;
      if (!save(u, n)) return false;
      if (how.guard >= 3) {
        u.older = last; u.older_bad = last_bad; u.renew = true;
        for (auto &x : u.agreed) release(u, x.first, {w.cycle, w.address, x.second, 15, 0, 0});
        u.agreed.clear();
      }
      u.stage++; u.tries = 0;
      next_stage(u);
      return true;
    }
    if (w.address == FINISHED) {
      if (how.guard >= 2 && gold && (u.stage != gold->stage || !u.latch.empty())) return false;
      next_stage(u);
      u.finish = cycle;
      return true;
    }
    if (how.guard >= 2) {
      if (i < LATCHES) { u.latch[i] = w.value; return w.be == 15; }
      i = (w.address - MIRROR) / 4;
      if (i >= LATCHES) return true;
      auto first = u.latch.find(i);
      if (w.be != 15 || first == u.latch.end() || first->second != ~w.value) return false;
      if (how.guard >= 4 && !u.stage && i >= PORTS && (i - PORTS >= inputs.size() || ~w.value != input(u, 0, i - PORTS)))
        return false;  // not the confirmed input
      if (i < PORTS && how.guard >= 3) u.agreed[i] = ~w.value;
      else if (i < PORTS) release(u, i, {w.cycle, w.address, ~w.value, 15, 0, 0});
      u.latch.erase(i);
    } else if (i < PORTS) release(u, i, w);
    return true;
  }
  void release(Unit &u, uint32_t i, const Waiting &w) {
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
  static uint32_t decode(int s, uint32_t v) {  // from the form in which source s sends it
    if (s == 1) return v >> 11 | v << 21;
    if (s != 2) return v;
    uint32_t w = 0;
    for (int b = 0; b < 32; b++) w |= (v >> b & 1) << (31 - b);
    return w;
  }
  void ask(Unit &u) {  // for all inputs, before the first one is read
    const auto &x = u.source;
    const int sources = how.guard >= 5 ? 3 : how.guard >= 4 ? 2 : 1;
    for (int k = 0; k < ASKS && !u.given; k++) {
      const unsigned who = u.asked++ < x.times ? x.who : 0;
      std::vector<uint32_t> error;  // in the values that are not thrown away
      for (int s = 0; s < sources; s++) {
        const bool hit = who >> s & 1;
        const uint32_t e = !hit ? 0 : x.wire && sources == 3 ? decode(s, x.mask) : x.mask;
        if (hit && sources > 1 && !x.valid) continue;  // one or two wrong bits never fit the check bits
        if (hit && sources == 3 && (x.old || (inputs[x.word] ^ e) > largest)) continue;
        error.push_back(e);
      }
      bool agree = error.size() >= std::min<size_t>(sources, 2);
      for (uint32_t e : error) agree &= e == error[0];
      if (!agree) continue;
      u.given = true; u.wrong[0] = error.front(); u.wrong[1] = error.back();
    }
    u.refused = !u.given;
  }
  uint32_t input(const Unit &u, int path, uint32_t i) const { return inputs[i] ^ (i == u.source.word ? u.wrong[path] : 0); }
  void feed(Unit &u, int path, uint32_t i) {
    if (!gold) last_input = cycle;
    if (!u.given) ask(u);
    uint64_t m = u.buffer.path == path && u.buffer.word == i ? u.buffer.mask : 0;
    u.drd = path ? ~input(u, 1, i) : input(u, 0, i);
    if (how.code) u.dflip = m; else u.drd ^= (uint32_t)m;
  }
  void set_bad(Unit &u, uint32_t i, uint64_t v) { if (v) u.bad[i] = v; else u.bad.erase(i); }
  bool upset(Unit &u, const std::string &reg) {  // a fault in the memory
    unsigned i, c, valid, times, wire, old; unsigned long long m;
    const uint64_t most = how.code ? 1ull << 39 : 1ull << 32;
    if (sscanf(reg.c_str(), "source:%u:%u:%llx:%u:%u:%u:%u", &c, &i, &m, &valid, &times, &wire, &old) == 7) {
      if (!c || c > 7 || i >= inputs.size() || !m || m >> 32) return false;
      u.source = {c, i, (uint32_t)m, valid != 0, (int)times, wire != 0, old != 0};
      return true;
    }
    if (sscanf(reg.c_str(), "buffer:%u:%u:%llx", &c, &i, &m) == 3) {
      if (c > 1 || i >= inputs.size() || !m || m >= most) return false;
      if (u.given) u.buffer = {(int)c, i, m};
      return true;
    }
    if (reg.compare(0, 3, "ram")) return false;
    bool both = !reg.compare(0, 11, "ram+backup:");
    if (sscanf(reg.c_str() + (both ? 11 : 4), "%u:%llx", &i, &m) != 2 || i >= WORDS || !m || m >= most) return false;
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
    if (cycle <= last_input && ((u.source.mask && !u.given) || u.buffer.mask)) return false;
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
      const uint32_t in = (a - INPUT) / 4, twin = (a - MIRROR_INPUT) / 4;
      if (i < WORDS) fetch(u, i, u.drd, u.dflip);
      else if (how.guard >= 2 && in < inputs.size()) feed(u, 0, in);
      else if (how.guard >= 2 && twin < inputs.size()) feed(u, 1, twin);
      else u.derr = 1;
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
    } else if (a == FINISHED || a == EXCEPTION || a == CHECKPOINT || (a - PORT) / 4 < PORTS ||
               (how.guard >= 2 && (a == STAGE || a == MIRROR_STAGE || (a - PORT) / 4 < LATCHES || (a - MIRROR) / 4 < LATCHES))) {
      u.waiting.push_back({cycle, a, d, be, 0, 0});
    } else u.derr = 1;
  }
  void drop(Unit &u) {  // forget the waiting stores and reset the processor
    for (size_t i = u.waiting.size(); i--;) {
      uint32_t w = (u.waiting[i].address - BASE) / 4;
      if (w < WORDS) { u.ram[w] = u.waiting[i].old; set_bad(u, w, u.waiting[i].old_bad); }
    }
    u.waiting.clear(); u.quiet();
    u.renew = false; u.reset = RESET;
  }
  void restart(Unit &u) {
    drop(u);
    if (how.cold == 3 && u.tries < 2 && trusted(u.backup_bad)) {
      u.tries++;
      u.ram = u.backup; u.bad = u.backup_bad;
    } else if (how.guard >= 3 && !u.older.empty() && trusted(u.older_bad)) {  // one stage further back
      u.ram = u.backup = u.older; u.bad = u.backup_bad = u.older_bad;
      u.older.clear(); u.older_bad.clear();
      u.stage--; u.tries = 1;
    } else if (how.cold) {  // a damaged backup is not used: back to the program image
      u.ram = u.backup = image; u.bad.clear(); u.backup_bad.clear(); u.older.clear(); u.older_bad.clear();
      u.stage = 0; u.tries = 0;
    }
    u.latch.clear(); u.agreed.clear(); u.given = false; u.buffer = {}; u.first = 0; u.since = cycle;
    u.restarts++;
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
      const bool late = how.guard && gold && cycle - u.since > longest + longest / 4 + 100;
      if (late || (how.react && get(O_MINOR, 3, l))) { restart(u); continue; }
      access(u, l);
      size_t n = 0; bool good = true;
      while (good && !u.renew && n < u.waiting.size() && u.waiting[n].cycle <= cycle - how.hold && u.finish < 0) good = deliver(u, n++);
      u.waiting.erase(u.waiting.begin(), u.waiting.begin() + n);
      if (!good) restart(u);
      else if (u.renew) drop(u);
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
  if (mode == "inputs") { printf("%d %d\n", (int)inputs.size(), y.last_input); return 0; }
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
    std::vector<std::string> end(n); std::vector<char> flipped(n), half(n);
    for (int open = n; open;) {
      bool flips = false;
      for (int l = 0; l < n; l++) {
        if (!end[l].empty() || (half[l] ? x[l].cycle != y.cycle - 2 : flipped[l] || x[l].cycle != y.cycle - 1)) continue;
        flipped[l] = flips = true;
        const std::string &reg = x[l].reg;
        const size_t plus = reg.find('+');
        bool known;
        if (reg.find(':') != std::string::npos) known = y.upset(y.unit[l], reg);
        else if (plus == std::string::npos) known = y.sim.flip(reg, x[l].bit, l);
        else { known = y.sim.flip(half[l] ? reg.substr(plus + 1) : reg.substr(0, plus), x[l].bit, l); half[l] = !half[l]; }
        if (!known) { end[l] = "unknown"; open--; }
      }
      if (flips) y.sim.settle();
      size_t k = y.cycle / EVERY;
      W other = ~(W)0;  // lanes not back on the fault-free path
      if (Sim::snapshots && !full && y.cycle % EVERY == 0 && k < states.size())
        other = y.sim.differs(states[k], false) | y.sim.differs(states[k], true);
      for (int l = 0; l < n; l++) {
        const Unit &u = y.unit[l];
        if (!flipped[l] || !end[l].empty()) continue;
        if (u.refused) end[l] = "no-input";
        else if (u.finish >= 0) end[l] = "done";
        else if (half[l]) continue;  // the second flip comes next
        else if (!(other >> l & 1) && u.same(units[k]) && y.harmless(u)) end[l] = "same";
        else if (u.restarts > MAX_RESTARTS * (how.guard >= 3 ? 2 : 1)) end[l] = "gave-up";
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
