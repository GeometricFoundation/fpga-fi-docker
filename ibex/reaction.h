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
// If two restarts from one backup do not help, the image is loaded again (from
// guard 3 on the backup before is tried first, and the fifth restart uses the image).
//
// Guard 1 adds a watchdog, for stages that take too long, and restarts after an
// exception. Guard 2 adds the comparison for programs with a twin path (paths.c),
// which the paths themselves never do: a value leaves only if both report it, a
// backup is made only if they agree on the whole stage, and none can be skipped or added.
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
// Guard 6 has two processors, each with a memory and a backup of its own. One runs
// the first path, the other the twin; the one that waits is held in reset. The
// system outside passes the turn, compares and saves both memories at the end of a
// stage. A processor that raises two alerts is excluded: the other then runs both
// paths, each still in its own memory. Guard 7 adds a spare memory: after an alert
// the processor at work gets the spare. The memory it leaves is tested with every
// pattern and becomes the new spare only if all its cells work. The model takes
// this test, the comparison and the switches to be free of faults.
//
// Torus confines the paths by the shape of the memory, not by a rule that a program
// or the processor could break. It is a discrete reading of "Geometric Containment in
// Nested Simulation Hierarchies" (M. Medesani, rev. 2.0, Zenodo), sections 4.3 and 7:
// - closed space: the addresses of a path run around a ring and come back to its
//   start, so no address leads outside; there is no "outside" to be refused;
// - time: the turn, kept by a counter outside the processor, says which ring is
//   there. The ring of the other path is not connected during a turn;
// - the invariant of the boundary: every word is stored with its position in space
//   and time mixed into its check bits, so a word met elsewhere does not fit;
// - time also closes the doors: in the turn of one path the ports, inputs and stage
//   counter of the other are not there, and using them counts as an alert;
// - the closed walk: like a figure that leaves a screen on one side and comes back on
//   the other, walkers go round each ring without end and add up all stored bits. Each
//   bit has a weight of its own, a power of x in GF(2^64), so that one or two wrong bits
//   never cancel. Every store changes the expected total by what it really replaced. A
//   round must close at that total: one wrong bit anywhere, read or not, keeps it open
//   and counts as an alert. A store cannot hide it, the total still remembers it.
// - two walkers go in opposite directions, each with a total of its own. Both must
//   close, so one that is broken and always says "closed" is not enough.
// The walk takes time. The memory has two ports; while a program runs the walkers have
// one, and a round of 2,048 words takes 4,096 cycles. At the end of a stage, and of the
// program, the processor is held in reset for a whole new round on both ports, 2,048
// cycles; only then do results leave, and what the first walker reads is the backup.
// A restore copies and counts too: 2,048 cycles for each copy that is tried.
// With one processor each ring is half of the memory, with two a whole memory.
//
// Everything outside the processors is called the arbiter here. With 1 copy its registers and
// decisions are taken as they are. With 3 copies
// - every register exists three times, and each copy has 64 parity bits, one for each column of its
//   registers. In every cycle a copy that does not fit its parity is left out, the others vote bit by
//   bit, and all three take over the result. If no copy fits, the system starts again from the image;
// - three judges take every decision. "Go on" needs all of them. A judge that is alone against the two
//   others twice is excluded, so one that always says no cannot stop the system either.
// Each output goes out three times: whoever receives it has to vote.
//
// "register" can be two names joined by +, the second flipped one cycle later.
// Faults can also hit the memory: "register" is then ram:WORD:MASK, the wrong
// bits of a stored word in hexadecimal, and "bit" is not used; ram+backup:WORD:MASK
// hits the same word in the backup too.
// source:WHO:WORD:MASK:VALID:TIMES:WIRE:OLD is a wrong input, the first TIMES times.
// WHO has a bit for each source that sends it, MASK is what is wrong in the value,
// or with WIRE in what is sent; with VALID the check bits fit it, and with OLD it
// comes with the number of an old record.
// cell:ARRAY:WORD:BIT:VALUE is a memory cell stuck for good, stuck:CPU:VALUE:REGISTER
// a flip-flop stuck for good in one processor. WORD + WORDS is the second memory.
// address:DATA:BIT is a wrong wire of the memory address, for the next fetch, or the
// next load or store with DATA.
// ram2:WORD:MASK:WORD:MASK hits two words, total:RING:WALKER:BIT the total that a walker expects, and
// blind:WALKER:WORD:MASK a word of the memory while that walker always says "closed".
// buffer:PATH:WORD:MASK hits a confirmed input on its way to one path.
// arbiter:COPIES:FIELD:BIT:HOW hits a register of the arbiter in the copies of the bit set COPIES, once
// (HOW 0) or stuck at 0 (2) or 1 (3) for good; mode "arbiter" lists the fields. judge:COPIES:SAYS:WORD:MASK
// makes judges say yes (1) or no (0) for ever, and hits a word of the memory if MASK is not 0.
//
// Code 0 is a memory without check bits; with 1 every word is stored with its 7 check bits (32 to
// 38), which Ibex checks; with 2 the memory also corrects single errors.
static const uint32_t PORT = 0x20000100, PORTS = 64;  // numbered outputs of the programs with checkpoints
static const uint32_t MIRROR = 0x20000800, LATCHES = 256, CHECKPOINT = 0x2000000C,
                      STAGE = 0x20000010, MIRROR_STAGE = 0x20000014, INPUT = 0x20001000, MIRROR_INPUT = 0x20001400,
                      TURN = 0x20000018;  // reads 1 or 2 if a processor runs only the first or the twin path
static const int ASKS = 3;
static std::vector<uint32_t> inputs;  // what the sources send, and the largest value allowed, from PROGRAM.in
static uint32_t largest = ~0u;
static const int RESET = 4, MAX_RESTARTS = 3, EVERY = 64;
struct Reaction { bool react; int hold, cold, code, guard; bool torus; int copies; };
struct Waiting { int cycle; uint32_t address, value, be, old; uint64_t old_bad; int bank; };

static uint64_t covers(uint32_t be) {  // stored bits that a store writes anew
  uint64_t m = be == 15 ? 0x7full << 32 : 0;
  for (int b = 0; b < 4; b++) if (be >> b & 1) m |= 0xffull << 8 * b;
  return m;
}

struct Scar { int cycle; uint32_t word; uint64_t bits; bool store; };  // torus: a difference between a ring and its total

static uint64_t around(const Scar &s) {  // what it changes in the total of the walk
  static std::vector<uint64_t> weight;  // of bit 0 of each word; every bit has another power of x
  auto next = [](uint64_t v) { return v << 1 ^ (v >> 63 ? 0x1b : 0); };
  if (weight.empty())
    for (uint64_t v = 1, k = 0; k < WORDS * 39; k++, v = next(v)) if (k % 39 == 0) weight.push_back(v);
  uint64_t v = weight[s.word], total = 0;
  for (uint64_t m = s.bits; m; m >>= 1, v = next(v)) if (m & 1) total ^= v;
  return total;
}
struct Bank {  // a memory with its backups; ram holds what should be there, bad the wrong bits
  std::vector<Scar> scars, backup_scars, older_scars;
  std::vector<uint32_t> ram, backup, older;
  std::map<uint32_t, uint64_t> bad, backup_bad, older_bad;
  int array = 0; uint32_t base = 0;  // the physical memory in use, and where this one starts in it
};

struct Unit {  // one system: a processor with its memory, or two that take turns
  int irv = 0, ierr = 0, drv = 0, derr = 0; uint32_t ird = 0, drd = 0;  // memory answers for the next cycle
  uint64_t iflip = 0, dflip = 0;                    // wrong bits in them
  int reset = 0, restarts = 0, finish = -1;
  uint32_t stage = 0, first = 0;                    // stage of the backup, stage reached by the first path
  int since = 0, tries = 0, attempts = 0;           // start of this stage, restarts from this backup, and in all
  std::map<uint32_t, uint32_t> latch;               // values that wait for the twin path
  std::map<uint32_t, uint32_t> agreed;              // guard 3: values that wait for the end of the stage
  Bank bank[2]; int turn = 0;                       // the second is for the twin, if it has a processor of its own
  int spare = -1, excluded = -1, alerts[2] = {0, 0};  // free memory, processor no longer used, alerts of each
  struct { int array = -1; uint32_t word = 0; int bit = 0; bool value = false; } cell;  // stuck for good
  int wire = -1; bool wire_data = false;            // address bit that is wrong in the next access
  std::string reg; int reg_cpu = 0, reg_bit = 0, reg_value = 0;                          // the same, for a flip-flop
  bool renew = false;                               // guard 3: a path has ended its turn
  bool given = false, refused = false; int asked = 0;  // the inputs are here; they could not be confirmed
  struct { unsigned who = 0; uint32_t word = 0, mask = 0; bool valid = false; int times = 0; bool wire = false, old = false; } source;
  std::vector<uint32_t> confirmed[2];               // the inputs, as given to each path
  struct { int path = 0; uint32_t word = 0; uint64_t mask = 0; } buffer;  // wrong bits on the way to one path
  bool escaped = false;  // a wrong value reached the outside world
  std::vector<uint32_t> port = std::vector<uint32_t>(PORTS); uint64_t written = 0;
  std::vector<Waiting> waiting;
  Waiting pending = {-1, 0, 0, 0, 0, 0, 0};         // torus: the end of a stage, while the walkers count
  int round = 0;                                    // first cycle of their round
  uint64_t sum[2][2] = {};                          // wrong bits in the totals of each ring, for each walker
  int blind = 0;                                    // walkers that always say "closed"
  struct { unsigned copies = 0, field = 0, bit = 0, how = 0; } arbiter;  // a fault in its registers
  unsigned yes = 0, no = 0; bool touched = false;   // judges that always say so; the arbiter has a fault
  int out = 0, dissent[3] = {0, 0, 0};              // judges excluded, times each was alone against two
  uint64_t trace = FNV0;
  Bank &mem() { return bank[turn]; }
  uint64_t wrong_bits(const Bank &b, uint32_t i, uint32_t value, uint64_t errors) const {  // of a word that should hold value
    if (b.array != cell.array || b.base + i != cell.word) return errors;
    const uint64_t m = 1ull << cell.bit;
    return (value >> cell.bit & 1) == cell.value ? errors & ~m : errors | m;
  }
  uint64_t wrong_bits(const Bank &b, uint32_t i) const {
    auto e = b.bad.find(i);
    return wrong_bits(b, i, b.ram[i], e == b.bad.end() ? 0 : e->second);
  }
  uint64_t stuck(const Bank &b, uint32_t i) const {  // what the broken cell changes in this word
    return b.array == cell.array && b.base + i == cell.word ? wrong_bits(b, i, b.ram[i], 0) : 0;
  }
  void quiet() { irv = ierr = drv = derr = 0; ird = drd = 0; iflip = dflip = 0; }
  bool same(const Unit &o) const {
    return irv == o.irv && ierr == o.ierr && drv == o.drv && derr == o.derr && ird == o.ird && drd == o.drd && !iflip && !dflip &&
           !restarts && reset == o.reset && !escaped && finish == o.finish && waiting.empty() && o.waiting.empty() &&
           written == o.written && port == o.port && turn == o.turn && bank[0].ram == o.bank[0].ram && bank[1].ram == o.bank[1].ram && latch == o.latch && agreed == o.agreed &&
           stage == o.stage && first == o.first && since == o.since &&
           pending.cycle == o.pending.cycle && round == o.round;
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

  int banks() const { return how.guard >= 6 || how.torus ? 2 : 1; }  // one for each path, or one for both
  uint32_t span() const { return how.torus && how.guard < 6 ? WORDS / 2 : WORDS; }  // words around a ring
  int cpu(const Unit &u) const { return how.guard < 6 ? 0 : u.excluded < 0 ? u.turn : 1 - u.excluded; }
  static uint64_t place(int bank, uint32_t i) {  // position in time and space, mixed into the check bits
    static const int column[12] = {7, 11, 13, 14, 19, 21, 22, 25, 26, 28, 35, 37};
    uint64_t t = bank ? column[11] : 0;
    for (int b = 0; b < 11; b++) if (i >> b & 1) t ^= column[b];
    return t << 32;
  }
  uint32_t word(uint32_t a, bool fetched) const {  // WORDS or more if there is no memory at this address
    const uint32_t i = (a - BASE) / 4;
    return how.torus && (fetched || a >> 13 != PORT >> 13) ? i % span() : i;  // the ports are not memory
  }
  void misplace(Unit &u, bool data, int &bank, uint32_t &i) const {  // where the access really goes
    if (u.wire < 0 || u.wire_data != data) return;
    if (1u << u.wire < span()) i ^= 1u << u.wire; else bank ^= 1;
    u.wire = -1;
  }
  void boot() {
    Unit u;
    for (auto &c : u.confirmed) c.assign(inputs.size(), 0);
    for (int i = 0; i < banks(); i++) {
      u.bank[i].ram = u.bank[i].backup = image;
      if (how.guard >= 6) u.bank[i].array = i; else u.bank[i].base = i * span();
    }
    if (how.guard >= 7) u.spare = 2;
    unit.assign(1, u); cycle = 0;
    memset(sim.in, 0, sizeof sim.in);
    sim.restart();
    for (int i = 0; i < RESET; i++) { sim.eval(0); sim.clock(0); }
  }
  bool ok(Unit &u, bool real) const {  // a decision of the arbiter, where "real" is the right one
    int yes = 0, no = 0, who = 0;
    for (int c = 0; c < (how.copies == 3 ? 3 : 1); c++) {
      if (u.out >> c & 1) continue;
      if ((u.yes >> c & 1) || (real && !(u.no >> c & 1))) yes++; else { no++; who = c; }
    }
    if (no == 1 && yes == 2 && ++u.dissent[who] == 2) u.out |= 1 << who;
    return !no;
  }
  // All registers of the arbiter: f(group, value, width) returns the new value. C is control, D are held values.
  template <class F> void registers(Unit &u, F f) const {
    auto number = [&](auto &x, int width, int shift = 0) {
      const uint64_t v = (uint64_t)((int64_t)x + shift) & ((1ull << width) - 1), n = f('C', v, width);
      if (n != v) x = static_cast<typename std::decay<decltype(x)>::type>((int64_t)n - shift);
    };
    auto timer = [&](int &start, int width) {  // the hardware counts the cycles since then
      const uint64_t v = (uint64_t)std::max(0, cycle - start) & ((1ull << width) - 1), n = f('C', v, width);
      if (n != v) start = cycle - (int)n;
    };
    auto entry = [&](std::map<uint32_t, uint32_t> &m, uint32_t i) {
      auto e = m.find(i);
      const bool there = e != m.end(), stays = f('D', there, 1);
      const uint32_t v = there ? e->second : 0, n = f('D', v, 32);
      if (stays && (!there || n != v)) m[i] = n;
      if (!stays && there) m.erase(i);
    };
    number(u.stage, 8); number(u.first, 8); number(u.turn, 1); number(u.renew, 1); number(u.reset, 12);
    number(u.tries, 2); number(u.attempts, 3); number(u.given, 1); timer(u.since, 16);
    bool done = u.finish >= 0, was = done;
    number(done, 1);
    if (done != was) u.finish = done ? cycle : -1;
    if (how.torus) {
      timer(u.round, 12);
      bool wait = u.pending.cycle >= 0, end = u.pending.address == FINISHED;
      const bool wait0 = wait, end0 = end;
      number(wait, 1); number(end, 1);
      if (wait != wait0) u.pending.cycle = wait ? cycle : -1;
      if (end != end0) u.pending.address = end ? FINISHED : MIRROR_STAGE;
    }
    if (how.guard >= 6) {
      number(u.excluded, 2, 1); number(u.spare, 2, 1); number(u.alerts[0], 2); number(u.alerts[1], 2);
      number(u.bank[0].array, 2); number(u.bank[1].array, 2);
    }
    if (how.copies == 3) { number(u.out, 3); for (int &d : u.dissent) number(d, 2); }
    for (auto &c : u.confirmed) for (uint32_t &x : c) x = f('D', x, 32);
    for (uint32_t i = 0; i < LATCHES; i++) entry(u.latch, i);
    for (uint32_t i = 0; i < PORTS; i++) entry(u.agreed, i);
    for (uint32_t i = 0; i < PORTS; i++) {  // the outputs
      const bool there = u.written >> i & 1, stays = f('D', there, 1);
      const uint32_t v = u.port[i], n = f('D', v, 32);
      if (stays == there && (n == v || !there)) continue;
      u.port[i] = n; u.written = (u.written & ~(1ull << i)) | (uint64_t)stays << i;
      if (gold && stays && (!(gold->written >> i & 1) || gold->port[i] != n)) u.escaped = true;
    }
  }
  std::vector<uint64_t> pack(Unit &u) const {
    std::vector<uint64_t> v;
    registers(u, [&](char, uint64_t x, int) { v.push_back(x); return x; });
    return v;
  }
  int position(const Unit &u) const {  // words that the walkers have read in this round
    const int t = std::max(0, cycle - u.round);
    return std::min<int>(WORDS, u.pending.cycle >= 0 ? t : t / 2);
  }
  void load(Unit &u, const std::vector<uint64_t> &now) {  // new register values, and what follows from them
    const int processor = cpu(u), at = position(u), array[2] = {u.bank[0].array, u.bank[1].array};
    const bool waited = u.pending.cycle >= 0;
    size_t k = 0;
    registers(u, [&](char, uint64_t, int) { return now[k++]; });
    for (int b = 0; b < 2; b++) if (u.bank[b].array != array[b]) rewire(u, b);
    if (how.torus)  // a walker that jumps leaves words out or counts them twice (only their data, to keep it simple)
      for (int p = std::min(at, position(u)), end = std::max(at, position(u)); p < end; p++)
        for (int w = 0; w < 2; w++) {
          const uint32_t i = w ? WORDS - 1 - p : p;
          for (int b = 0; b < 2; b++)
            if (how.guard >= 6 || i / span() == (uint32_t)b) u.sum[b][w] ^= around({0, i % span(), u.bank[b].ram[i % span()], false});
        }
    if (!waited && u.pending.cycle >= 0) drop(u);
    if (cpu(u) != processor) { u.quiet(); u.reset = std::max(u.reset, RESET); }  // the other processor starts
  }
  void rewire(Unit &u, int b) {  // a switch connects another memory: that of the other path, or one with nothing in it
    Bank &k = u.bank[b]; const Bank &o = u.bank[1 - b];
    const bool other = k.array == o.array;
    for (uint32_t i = 0; i < WORDS; i++) {
      const auto was = k.bad.find(i);
      const auto there = o.bad.find(i);
      const uint32_t now = other ? o.ram[i] : 0;
      const uint64_t before = was == k.bad.end() ? 0 : was->second;
      uint64_t wrong = other && there != o.bad.end() ? there->second : 0;
      if (how.code) wrong ^= other ? how.torus ? place(0, i) ^ place(1, i) : 0 : 3ull << 32;
      scar(k, i, (k.ram[i] ^ now) ^ before ^ wrong, false);
      k.ram[i] = now; set_bad(k, i, wrong);
    }
  }
  void scrap(Unit &u) {  // no copy of the arbiter can be trusted: everything starts again
    drop(u);
    for (int b = 0; b < banks(); b++) { u.bank[b].array = how.guard >= 6 ? b : 0; u.bank[b].base = how.guard >= 6 ? 0 : b * span(); }
    u.spare = how.guard >= 7 ? 2 : -1; u.excluded = -1; u.alerts[0] = u.alerts[1] = 0;
    u.out = u.dissent[0] = u.dissent[1] = u.dissent[2] = 0;
    u.finish = -1; u.port.assign(PORTS, 0); u.written = 0;
    u.attempts = 4;  // restart takes the image
    restart(u);
    u.attempts = 0;
  }
  void arbitrate(Unit &u) {  // the fault in the registers, then the vote
    const auto &x = u.arbiter;
    const std::vector<uint64_t> right = pack(u);
    auto parity = [](const std::vector<uint64_t> &v) { uint64_t p = 0; for (uint64_t y : v) p ^= y; return p; };
    std::vector<uint64_t> copy[3]; std::vector<int> good;
    const uint64_t m = 1ull << x.bit;
    for (int c = 0; c < (how.copies == 3 ? 3 : 1); c++) {
      copy[c] = right;
      uint64_t fits = parity(right);
      if (x.copies >> c & 1) {
        uint64_t &v = x.field < right.size() ? copy[c][x.field] : fits;
        v = !x.how ? v ^ m : x.how == 3 ? v | m : v & ~m;
      }
      if (how.copies != 3 || parity(copy[c]) == fits) good.push_back(c);
    }
    if (good.empty() || (good.size() == 2 && copy[good[0]] != copy[good[1]])) return scrap(u);
    std::vector<uint64_t> now = copy[good[0]];
    if (good.size() == 3)
      for (size_t i = 0; i < now.size(); i++)
        now[i] = (copy[0][i] & copy[1][i]) | (copy[0][i] & copy[2][i]) | (copy[1][i] & copy[2][i]);
    if (now != right) load(u, now);
  }
  void next_stage(Unit &u) { if (!gold && !how.torus) longest = std::max(longest, cycle - u.since); u.since = cycle; }
  static bool whole(const std::vector<Scar> &scars) {
    uint64_t total = 0;
    for (const Scar &s : scars) total ^= around(s);
    return !total;
  }
  int met(const Unit &u, int ring, uint32_t i, int walker, bool pause) const {  // when the walker reads this word
    uint32_t at = how.guard < 6 ? ring * span() + i : i;
    if (walker) at = WORDS - 1 - at;
    return u.round + (pause ? at : 2 * at + walker);
  }
  bool closed(const Unit &u, bool pause, bool all = false) const {  // torus: this round, or with "all" a later one
    for (int b = 0; b < banks(); b++)
      for (int w = 0; w < 2; w++) {
        uint64_t total = u.sum[b][w];
        for (const Scar &s : u.bank[b].scars)
          if (all || s.cycle + (s.store ? how.hold : 0) <= met(u, b, s.word, w, pause)) total ^= around(s);
        if (total && !(u.blind >> w & 1)) return false;
      }
    return true;
  }
  void count(Unit &u) {  // torus: the round at the end of a stage is over
    const uint32_t a = u.pending.address;
    u.pending.cycle = -1;
    if (!ok(u, closed(u, true))) return restart(u);
    if (a == FINISHED) { u.finish = cycle; return; }
    if (!save(u, 0)) return restart(u);
    complete(u);
    u.turn ^= 1; u.round = cycle + 1;
  }
  void complete(Unit &u) {  // a stage is agreed on and saved
    if (how.guard >= 3) {
      for (auto &x : u.agreed) release(u, x.first, {cycle, 0, x.second, 15, 0, 0, 0});
      u.agreed.clear();
    }
    u.stage++; u.tries = 0;
    next_stage(u);
  }
  bool door(const Unit &u, uint32_t a) const {  // torus: false if this address belongs to the turn of the other path
    if (!how.torus) return true;
    const bool twin = a == MIRROR_STAGE || (a - MIRROR) / 4 < LATCHES || (a - MIRROR_INPUT) / 4 < LATCHES;
    const bool first = a == STAGE || a == FINISHED || (a - PORT) / 4 < LATCHES || (a - INPUT) / 4 < LATCHES;
    return u.turn ? !first : !twin;
  }
  void scar(Bank &b, uint32_t i, uint64_t bits, bool store) const {
    if (how.torus && bits) b.scars.push_back({cycle, i, bits, store});
  }
  bool deliver(Unit &u, size_t n) {  // waiting store n leaves; false if the system finds an error
    const Waiting &w = u.waiting[n];
    uint32_t i = (w.address - PORT) / 4;
    if (w.address == EXCEPTION) return ok(u, !how.guard);
    if (w.address < BASE + 4 * WORDS && w.address >= BASE) return true;
    if (!ok(u, door(u, w.address))) return false;
    if (w.address == STAGE) { u.first = w.value; u.renew = how.guard >= 3; return true; }
    if (w.address == CHECKPOINT || w.address == MIRROR_STAGE) {
      if (how.guard >= 2 && !ok(u, ~w.value == u.stage + 1 && u.first == u.stage + 1 && u.latch.empty() &&
                                   !(gold && u.stage >= gold->stage))) return false;  // there is a last stage
      if (how.cold != 3) return true;
      if (how.torus) { u.pending = w; return true; }
      if (!save(u, n)) return false;
      u.renew = how.guard >= 3;
      complete(u);
      return true;
    }
    if (w.address == FINISHED) {
      if (how.guard >= 2 && gold && !ok(u, u.stage == gold->stage && u.latch.empty())) return false;
      if (how.torus) { u.pending = w; return true; }
      next_stage(u);
      u.finish = cycle;
      return true;
    }
    if (how.guard >= 2) {
      if (i < LATCHES) { u.latch[i] = w.value; return ok(u, w.be == 15); }
      i = (w.address - MIRROR) / 4;
      if (i >= LATCHES) return true;
      auto first = u.latch.find(i);
      bool equal = w.be == 15 && first != u.latch.end() && first->second == ~w.value;
      if (how.guard >= 4 && !u.stage && i >= PORTS)  // it must be the confirmed input
        equal = equal && i - PORTS < inputs.size() && ~w.value == input(u, 0, i - PORTS);
      if (!ok(u, equal)) return false;
      if (i < PORTS && how.guard >= 3) u.agreed[i] = ~w.value;
      else if (i < PORTS) release(u, i, {w.cycle, w.address, ~w.value, 15, 0, 0, 0});
      u.latch.erase(i);
    } else if (i < PORTS) release(u, i, w);
    return true;
  }
  void release(Unit &u, uint32_t i, const Waiting &w) {
    if (gold && (w.be != 15 || !(gold->written >> i & 1) || gold->port[i] != w.value)) u.escaped = true;
    u.port[i] = w.value; u.written |= 1ull << i;
  }
  void fetch(Unit &u, bool data, uint32_t i, uint32_t &value, uint64_t &flip) {
    if (!gold) read[u.turn * WORDS + i] = cycle;
    int bank = u.turn; const uint64_t here = place(bank, i);
    misplace(u, data, bank, i);
    const Bank &b = u.bank[bank];
    uint64_t wrong = u.wrong_bits(b, i);
    if (how.torus && how.code) wrong ^= here ^ place(bank, i);
    value = how.code ? b.ram[i] : b.ram[i] ^ (uint32_t)wrong;
    flip = how.code ? wrong : 0;
  }
  static uint32_t decode(int s, uint32_t v) {  // from the form in which source s sends it
    if (s == 1) return v >> 12 | v << 20;  // an even number: after an odd one, two bits land where the reverse order puts them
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
      if (!ok(u, agree) || error.empty()) continue;
      u.given = true;
      for (int p = 0; p < 2; p++) { u.confirmed[p] = inputs; u.confirmed[p][x.word] ^= p ? error.back() : error.front(); }
    }
    u.refused = !u.given;
  }
  uint32_t input(const Unit &u, int path, uint32_t i) const { return u.confirmed[path][i]; }
  void feed(Unit &u, int path, uint32_t i) {
    if (!gold) last_input = cycle;
    if (!u.given) ask(u);
    uint64_t m = u.buffer.path == path && u.buffer.word == i ? u.buffer.mask : 0;
    u.drd = path ? ~input(u, 1, i) : input(u, 0, i);
    if (how.code) u.dflip = m; else u.drd ^= (uint32_t)m;
  }
  void set_bad(Bank &b, uint32_t i, uint64_t v) { if (v) b.bad[i] = v; else b.bad.erase(i); }
  bool upset(Unit &u, const std::string &reg, int bit) {  // a fault in the memory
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
    if (sscanf(reg.c_str(), "arbiter:%u:%u:%u:%u", &c, &i, &valid, &old) == 4) {
      std::vector<int> width;
      registers(u, [&](char, uint64_t v, int w) { width.push_back(w); return v; });
      if (how.copies == 3) width.push_back(64);  // the parity bits
      if (!c || c > (how.copies == 3 ? 7u : 1u) || i >= width.size() || (int)valid >= width[i] || old > 3 || old == 1) return false;
      u.arbiter = {c, i, valid, old}; u.touched = true;
      arbitrate(u);
      return true;
    }
    if (sscanf(reg.c_str(), "judge:%u:%u:%u:%llx", &c, &valid, &i, &m) == 4) {
      if (!c || c > (how.copies == 3 ? 7u : 1u)) return false;
      (valid ? u.yes : u.no) = c; u.touched = true;
      return !m || hit(u, i, m, false);
    }
    const int cpus = how.guard >= 6 ? 2 : 1;
    if (sscanf(reg.c_str(), "address:%u:%u", &c, &i) == 2) {
      if (c > 1 || i > 10) return false;
      u.wire = i; u.wire_data = c;
      return true;
    }
    if (sscanf(reg.c_str(), "cell:%u:%u:%u:%u", &c, &i, &valid, &old) == 4) {
      if ((int)c >= cpus || i >= WORDS || valid > 31) return false;
      u.cell = {(int)c, i, (int)valid, old != 0};
      for (Bank &k : u.bank) if (!k.ram.empty() && k.array == (int)c && i - k.base < span()) scar(k, i - k.base, u.stuck(k, i - k.base), false);
      return true;
    }
    unsigned j; unsigned long long o;
    if (sscanf(reg.c_str(), "total:%u:%u:%u", &c, &i, &j) == 3) {
      if (!how.torus || c > 1 || i > 1 || j > 63) return false;
      u.sum[c][i] ^= 1ull << j;
      return true;
    }
    if (sscanf(reg.c_str(), "blind:%u:%u:%llx", &c, &i, &m) == 3) {
      if (!how.torus || c > 1) return false;
      u.blind |= 1 << c;
      return hit(u, i, m, false);
    }
    if (sscanf(reg.c_str(), "ram2:%u:%llx:%u:%llx", &i, &m, &j, &o) == 4) return hit(u, i, m, false) && hit(u, j, o, false);
    int at = 0;
    if (sscanf(reg.c_str(), "stuck:%u:%u:%n", &c, &old, &at) == 2 && at) {
      u.reg = reg.substr(at); u.reg_cpu = c; u.reg_value = old != 0; u.reg_bit = bit;
      return (int)c < cpus;
    }
    if (reg.compare(0, 3, "ram")) return false;
    bool both = !reg.compare(0, 11, "ram+backup:");
    if (sscanf(reg.c_str() + (both ? 11 : 4), "%u:%llx", &i, &m) != 2) return false;
    return hit(u, i, m, both);
  }
  bool hit(Unit &u, uint32_t i, uint64_t m, bool both) {  // wrong bits in a stored word
    if (i >= WORDS * banks() || i % WORDS >= span() || !m || m >= (how.code ? 1ull << 39 : 1ull << 32)) return false;
    const int which = i / WORDS;
    Bank &k = u.bank[which];
    i %= WORDS;
    if (both) k.backup_bad[i] ^= m;
    if (both && how.torus) k.backup_scars.push_back({cycle, i, m, false});
    scar(k, i, m, false);
    for (auto &w : u.waiting)  // stores that are still on their way will overwrite it
      if (w.bank == which && w.address >= BASE && (w.address - BASE) / 4 == i) { w.old_bad ^= m; m &= ~covers(w.be); }
    auto b = k.bad.find(i);
    set_bad(k, i, (b == k.bad.end() ? 0 : b->second) ^ m);
    return true;
  }
  bool trusted(std::map<uint32_t, uint64_t> &bad) const {  // the check while a memory is copied
    if (!how.code) return true;  // nothing to check: wrong bits are copied too
    for (auto &b : bad) if (how.code == 1 || (b.second & (b.second - 1))) return false;
    bad.clear();  // single errors are corrected in the copy
    return true;
  }
  bool save(Unit &u, size_t n) {  // all memories, at waiting store n; the later ones are not part of the backup
    std::vector<Scar> copied[2];  // torus: wrong bits that were there when the first walker made the copy
    std::vector<uint32_t> ram[2]; std::map<uint32_t, uint64_t> bad[2];
    for (int b = 0; b < banks(); b++) {
      const Bank &k = u.bank[b];
      ram[b] = k.ram; bad[b] = k.bad;
      for (size_t j = u.waiting.size(); j-- > n + 1;) {
        uint32_t w = (u.waiting[j].address - BASE) / 4;
        if (w < WORDS && u.waiting[j].bank == b) { ram[b][w] = u.waiting[j].old; bad[b][w] = u.waiting[j].old_bad; }
      }
      for (const Scar &s : k.scars)
        if (s.cycle <= met(u, b, s.word, 0, true)) copied[b].push_back(s); else bad[b][s.word] ^= s.bits;
      const uint32_t cell = u.cell.word - k.base;
      if (!how.torus && k.array == u.cell.array && cell < span()) {
        auto e = bad[b].find(cell);
        bad[b][cell] = u.wrong_bits(k, cell, ram[b][cell], e == bad[b].end() ? 0 : e->second);
      }
      for (auto e = bad[b].begin(); e != bad[b].end();) e = e->second ? std::next(e) : bad[b].erase(e);
      if (!ok(u, trusted(bad[b]))) return false;
    }
    for (int b = 0; b < banks(); b++) {
      Bank &k = u.bank[b];
      if (how.guard >= 3) { k.older = k.backup; k.older_bad = k.backup_bad; k.older_scars = k.backup_scars; }
      k.backup = ram[b]; k.backup_bad = bad[b]; k.backup_scars = copied[b];
    }
    return true;
  }
  bool harmless(const Unit &u) const {  // no wrong bit will be read, as long as the run stays fault-free
    if (cycle <= last_input && ((u.source.mask && !u.given) || (u.given && (u.confirmed[0] != inputs || u.confirmed[1] != inputs)) || u.buffer.mask)) return false;
    if (u.touched) return false;
    if (u.cell.array >= 0 || !u.reg.empty() || u.wire >= 0) return false;
    for (int b = 0; b < 2; b++) {
      if (u.sum[b][0] || u.sum[b][1]) return false;
      if (!u.bank[b].scars.empty()) return false;  // the walk will find it
      if (how.cold == 3 && how.code && !u.bank[b].bad.empty()) return false;  // the next checkpoint reads every word
      for (auto &e : u.bank[b].bad) { auto r = read.find(b * WORDS + e.first); if (r != read.end() && r->second >= cycle) return false; }
    }
    return true;
  }
  uint32_t get(int first, int n, size_t l) const {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint32_t)(sim.out[first + i] >> l & 1) << i;
    return v;
  }
  void access(Unit &u, size_t l) {
    if (get(O_IREQ, 1, l)) {
      uint32_t i = word(get(O_IADDR, 32, l), true);
      u.irv = 1;
      if (i < WORDS) fetch(u, false, i, u.ird, u.iflip); else u.ierr = 1;
    }
    if (!get(O_DREQ, 1, l)) return;
    uint32_t a = get(O_DADDR, 32, l), i = word(a, false);
    u.drv = 1;
    if (!get(O_WE, 1, l)) {
      const uint32_t in = (a - INPUT) / 4, twin = (a - MIRROR_INPUT) / 4;
      if (i < WORDS) fetch(u, true, i, u.drd, u.dflip);
      else if (!ok(u, door(u, a))) u.derr = 1;
      else if (how.guard >= 2 && a == TURN) u.drd = banks() == 2 ? u.turn + 1 : 0;
      else if (how.guard >= 2 && in < inputs.size()) feed(u, 0, in);
      else if (how.guard >= 2 && twin < inputs.size()) feed(u, 1, twin);
      else u.derr = 1;
      return;
    }
    uint32_t d = get(O_WDATA, 32, l), be = get(O_BE, 4, l), mask = 0;
    for (int b = 0; b < 4; b++) if (be >> b & 1) mask |= 0xffu << 8 * b;
    if (i < WORDS) {
      int bank = u.turn; const uint64_t here = place(bank, i);
      const uint32_t meant = i; Bank &right = u.bank[bank];
      misplace(u, true, bank, i);
      Bank &k = u.bank[bank];
      if (&k != &right || i != meant) {  // one word changes, the total of another place is told
        const uint64_t change = (k.ram[i] ^ d) & mask;
        scar(k, i, change, true); scar(right, meant, change, true);
      }
      auto b = k.bad.find(i);
      uint64_t wrong = b == k.bad.end() ? 0 : b->second;
      u.waiting.push_back({cycle, BASE + 4 * i, d, be, k.ram[i], wrong, bank});
      wrong &= ~covers(be);
      if (how.torus && how.code) wrong ^= here ^ place(bank, i);
      set_bad(k, i, wrong);
      k.ram[i] = (k.ram[i] & ~mask) | (d & mask);
      scar(k, i, u.stuck(k, i), true);
    } else if (a == FINISHED || a == EXCEPTION || a == CHECKPOINT || (a - PORT) / 4 < PORTS ||
               (how.guard >= 2 && (a == STAGE || a == MIRROR_STAGE || (a - PORT) / 4 < LATCHES || (a - MIRROR) / 4 < LATCHES))) {
      u.waiting.push_back({cycle, a, d, be, 0, 0, -1});
    } else u.derr = 1;
  }
  void drop(Unit &u) {  // forget the waiting stores and reset the processor
    for (size_t i = u.waiting.size(); i--;) {
      uint32_t w = (u.waiting[i].address - BASE) / 4;
      if (w >= WORDS) continue;
      Bank &k = u.bank[u.waiting[i].bank];
      k.ram[w] = u.waiting[i].old; set_bad(k, w, u.waiting[i].old_bad);
    }
    for (Bank &k : u.bank)
      for (const Waiting &w : u.waiting)
        for (size_t i = k.scars.size(); i--;) if (k.scars[i].store && k.scars[i].cycle == w.cycle) k.scars.erase(k.scars.begin() + i);
    u.waiting.clear(); u.quiet();
    u.renew = false; u.reset = RESET;
  }
  void restart(Unit &u, bool alert = false) {  // alert: raised by the processor at work, not by the system
    drop(u);
    if (how.guard >= 6 && alert && ++u.alerts[cpu(u)] == 2 && u.excluded < 0) u.excluded = cpu(u);
    if (how.guard >= 7) {
      if (u.spare >= 0) std::swap(u.mem().array, u.spare);
      if (u.spare >= 0 && u.spare == u.cell.array) u.spare = -1;  // the test finds the broken cell
      for (Bank &k : u.bank) if (u.spare >= 0 && k.array == u.cell.array) { k.array = u.spare; u.spare = -1; }
    }
    // Which backups can be used, for all memories together. After four restarts, none.
    const bool stale = how.guard >= 3 && u.attempts >= 4;
    bool last = u.tries < 2 && !stale, before = how.guard >= 3 && !stale;
    for (Bank &k : u.bank) {
      const bool fits = whole(k.backup_scars) && trusted(k.backup_bad);
      last = last && ok(u, fits);
      if (&k == &u.bank[1] && banks() == 1) continue;
      const bool older = !k.older.empty() && whole(k.older_scars) && trusted(k.older_bad);
      before = before && !k.older.empty() && ok(u, older);
    }
    int copying = 0;  // torus: cycles to copy and count, for each copy that is tried
    if (how.torus) copying = WORDS * (1 + (!last && u.tries < 2 && !stale) + (!last && !before && !stale));
    for (Bank &k : u.bank) {
      if (k.ram.empty() || !how.cold) continue;
      if (how.cold == 3 && last) {
        k.ram = k.backup; k.bad = k.backup_bad; k.scars.clear(); k.backup_scars.clear();
      } else if (how.cold == 3 && before) {  // one stage further back
        k.ram = k.backup = k.older; k.bad = k.backup_bad = k.older_bad;
        k.older.clear(); k.older_bad.clear();
        k.scars.clear(); k.backup_scars.clear(); k.older_scars.clear();
      } else {  // a damaged backup is not used: back to the program image
        const int array = k.array; const uint32_t base = k.base;
        k = Bank(); k.ram = k.backup = image; k.array = array; k.base = base;
      }
      const uint32_t cell = u.cell.word - k.base;
      if (k.array == u.cell.array && cell < span()) scar(k, cell, u.stuck(k, cell), false);
    }
    if (how.cold == 3) {
      if (last) u.tries++;
      else if (before) { u.stage--; u.tries = 1; }
      else { u.stage = 0; u.tries = 0; }
    }
    u.turn = 0;
    u.latch.clear(); u.agreed.clear(); u.given = false; u.buffer = {}; u.first = 0; u.since = cycle + copying;
    u.reset += copying; u.round = cycle + 1 + copying; u.pending.cycle = -1;
    memset(u.sum, 0, sizeof u.sum);
    u.restarts++; u.attempts++;
  }
  void step() {
    for (Unit &u : unit) if (u.arbiter.how && u.finish < 0) arbitrate(u);  // stuck for good
    W run = ~(W)0;
    memset(sim.in, 0, sizeof sim.in);
    for (size_t l = 0; l < unit.size(); l++) {
      const Unit &u = unit[l]; W m = (W)1 << l;
      if (u.reset || u.pending.cycle >= 0) run &= ~m;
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
      if (u.pending.cycle >= 0) { if (cycle - u.round + 1 >= (int)WORDS) count(u); continue; }
      if (how.torus && cycle - u.round + 1 >= 2 * (int)WORDS) {
        if (!ok(u, closed(u, false))) { restart(u); continue; }
        u.round = cycle + 1;
      }
      if (u.reset) { u.reset--; continue; }
      for (uint32_t v : {get(0, O_IADDR, l), get(O_IADDR, 32, l), get(O_DADDR, 32, l), get(O_WDATA, 32, l)})
        u.trace = (u.trace ^ v) * FNV;
      const bool late = how.guard && gold && cycle - u.since > longest + longest / 4 + 100;
      const bool alert = late || (how.react && get(O_MINOR, 3, l));
      if (!ok(u, !alert)) { restart(u, alert); continue; }
      access(u, l);
      size_t n = 0; bool good = true;
      while (good && !u.renew && u.pending.cycle < 0 && n < u.waiting.size() && u.waiting[n].cycle <= cycle - how.hold && u.finish < 0) good = deliver(u, n++);
      u.waiting.erase(u.waiting.begin(), u.waiting.begin() + n);
      if (!good) restart(u);
      else if (u.pending.cycle >= 0) {  // the processor waits, and nothing it did later counts
        if (!gold) longest = std::max(longest, cycle - u.since);
        drop(u); u.round = cycle + 1;
      }
      else if (u.renew) { drop(u); if (banks() == 2) u.turn ^= 1; }
    }
    sim.clock(run); cycle++;
  }
};

static int resume(const std::vector<uint32_t> &image, Reaction how, const std::string &mode) {
  const bool full = mode == "full";
  Plant y(how, image);
  std::vector<Sim::State> states; std::vector<Unit> units;  // of the fault-free run, every EVERY cycles
  y.boot();
  std::vector<int> busy;  // cycles in which the processor runs
  std::vector<char> used;  // registers of the arbiter that are ever not 0
  while (y.unit[0].finish < 0) {
    if (!y.unit[0].reset && y.unit[0].pending.cycle < 0) busy.push_back(y.cycle);
    if (y.cycle % EVERY == 0) { states.push_back(y.sim.save()); units.push_back(y.unit[0]); }
    if (mode == "arbiter") {
      const auto v = y.pack(y.unit[0]);
      used.resize(v.size());
      for (size_t i = 0; i < v.size(); i++) used[i] |= v[i] != 0;
    }
    y.step();
    if (y.cycle > 100000 || y.unit[0].restarts) { fprintf(stderr, "the fault-free program does not finish\n"); return 1; }
  }
  const Unit gold = y.unit[0];
  if (mode == "inputs") { printf("%d %d\n", (int)inputs.size(), y.last_input); return 0; }
  if (mode == "busy") {  // as ranges
    for (size_t i = 0, k; i < busy.size(); i = k) {
      for (k = i + 1; k < busy.size() && busy[k] == busy[k - 1] + 1;) k++;
      printf("%d %d\n", busy[i], busy[k - 1]);
    }
    return 0;
  }
  if (mode == "arbiter") {  // number, group and width of all control registers, and of the held values in use
    int k = 0;
    y.registers(y.unit[0], [&](char group, uint64_t v, int width) {
      if (group == 'C' || used[k]) printf("%d %c %d\n", k, group, width);
      k++;
      return v;
    });
    return 0;
  }
  if (mode == "words") {
    for (auto &w : y.read) printf("%u %d\n", w.first, w.second);
    return 0;
  }
  if (mode == "golden") {
    printf("cycles %d trace %016llx\n", gold.finish, (unsigned long long)gold.trace);
    for (uint32_t i = 0; i < PORTS; i++) if (gold.written >> i & 1) printf("%u\n", gold.port[i]);
    return 0;
  }
  y.gold = &gold;  // a run is a hang only once the watchdog has had the time to act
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
    std::vector<Unit> last(n);
    std::vector<std::string> end(n); std::vector<char> flipped(n), half(n);
    for (int open = n; open;) {
      bool flips = false;
      for (int l = 0; l < n; l++) {
        if (!end[l].empty() || (half[l] ? x[l].cycle != y.cycle - 2 : flipped[l] || x[l].cycle != y.cycle - 1)) continue;
        flipped[l] = flips = true;
        const std::string &reg = x[l].reg;
        const size_t plus = reg.find('+');
        bool known;
        if (reg.find(':') != std::string::npos) known = y.upset(y.unit[l], reg, x[l].bit);
        else if (plus == std::string::npos) known = y.sim.flip(reg, x[l].bit, l);
        else { known = y.sim.flip(half[l] ? reg.substr(plus + 1) : reg.substr(0, plus), x[l].bit, l); half[l] = !half[l]; }
        if (!known) { end[l] = "unknown"; open--; }
      }
      for (int l = 0; l < n; l++) {
        const Unit &u = y.unit[l];
        if (u.reg.empty() || !end[l].empty() || y.cpu(u) != u.reg_cpu) continue;
        flips = true;
        if (!y.sim.flip(u.reg, u.reg_bit, l, u.reg_value)) { end[l] = "unknown"; open--; }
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
        else if (y.cycle > (gold.finish + RESET) * (1 + u.restarts) + TIMEOUT + (how.guard ? 2 * y.longest : 0)) end[l] = "hang";
        else continue;
        last[l] = u;  // the run goes on until the others end, but no longer counts
        open--;
      }
      if (open) y.step();
    }
    // End, restarts, wrong value sent out, all final outputs right, extra cycles, trace. The end is "late" with
    // the torus if a wrong bit came after the last count had passed: the next round finds it.
    for (int l = 0; l < n; l++) {
      const Unit &u = last[l];
      if (end[l] == "unknown") { printf("unknown\n"); continue; }
      bool same = end[l] == "same", done = same || end[l] == "done";
      bool right = same || (done && u.written == gold.written && u.port == gold.port);
      const bool late = how.torus && end[l] == "done" && !u.restarts && !y.closed(u, false, true);
      printf("%s %d %d %d %d %016llx\n", late ? "late" : done ? "done" : end[l].c_str(), u.restarts, u.escaped, right,
             end[l] == "done" ? u.finish - gold.finish : 0, (unsigned long long)u.trace);
    }
  }
  return 0;
}
