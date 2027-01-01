// Three units, two at work and one spare: a plain Ibex, a guardian (custode), a counter (sportello). Then, three channels (canale), two deposits (deposito), two memories.
// Faults: kind 1 flips flip-flop a of the processor of path c; 2 flip-flop a of the processor of unit c stuck at b; 7 flips flip-flop a in both processors;
// 8 inverts for one cycle node b of copy c of circuit a (0 guardian, 1 counter, 2 channel, 3 deposit); 9 the same node stuck at d;
// 5 flips bit c of output cell b of path a; 6 the same bit stuck at d; 20-29 the faults of a memory (rete.h): bank a, row b, bit c % 100, path c / 100, value d.
#define ONE_NET(n) (std::string(getenv("RETI") ? getenv("RETI") : ".") + "/" + n + ".net")
struct Nets {
  Rete g{ONE_NET((getenv("SENZA_TORO") ? "custodeP" : "custode"))}, s{ONE_NET("sportello" + std::to_string(PROGRAM))}, k{ONE_NET("canale")}, d{ONE_NET("deposito" + std::to_string(PROGRAM))};
  std::vector<int> wires = Memoria::wires(g), early_g = g.cone({"ird", "drd", "ival", "dval", "dwecho", "dbecho", "busy", "ok", "nok"}, {"ireq", "ia", "ifo", "dreq", "dwe", "seal", "dbe", "da", "dfo", "dw", "walk"}), early_s = s.cone({"irv", "ierr", "drv", "derr", "ird", "drd"}, {"ireq", "dreq", "dwe", "minor", "iaddr", "daddr", "wdata", "be", "ack"});
  const Rete &of(int what, int) const { return what == 0 ? g : what == 1 ? s : what == 2 ? k : d; }
};
static const Nets &nets() { static const Nets n; return n; }
static std::atomic<int> longest_stage{0}; static std::atomic<long> three_uses{0}, two_on_b{0}, longest_log{0};
static int patience = 260000;
#ifdef USE_VERILATOR
#define XX(a) #a
#define YY(a) XX(ombre##a.h)
#define ZZ(a) YY(a)
#include ZZ(PROGRAM)
#endif
struct Board : Outside {
#ifdef USE_VERILATOR
  Ombra_custode og[3]; Ombra_sportello os[2]; Ombra_canale ok[3]; Ombra_deposito od[2];
#define SHADOW(x) x
#else
#define SHADOW(x)
#endif
  struct Side { bool run = false, base = false, done = false; uint64_t trace = 1469598103934665603ull; };
  struct Lane { Side side[2]; Outer o, second; int exc = 0, fin = 0, hold = 0, time = 0, used = 0, passed = 0; bool alive = false, hit = false;
    int unit[2] = {0, 1}; int cpu(int p) const { return unit[p]; } uint64_t trace() const { return side[0].trace * 31 ^ side[1].trace; } } lane[64];
  const Nets &N = nets(); Sim sim[2]; int lanes = 0, idle[2] = {0, 0}, now[64]; bool say = getenv("SAY"); Motore guard[3], count[2], chan[3], depo[2]; Memoria *mem[2]; std::vector<uint32_t> img_words;
  W to[2][3], walking = 0, clr = 0, save_ = 0, run_[2], ink[2][39], sta[3][3], cq[2][43]; uint64_t cell[2][64][OUT]; int inx[2][64]; In out_[3][64];
  Board() { for (auto &m : mem) m = new Memoria; for (auto &x : guard) x.set(N.g, N.early_g), x.now = now; for (auto &x : count) x.set(N.s, N.early_s), x.now = now; for (auto &x : chan) x.set(N.k, {}), x.now = now; for (auto &x : depo) x.set(N.d, {}), x.now = now; }
  ~Board() { for (auto &m : mem) delete m; }
  int longest() override { return patience; }
  uint32_t gold(int i) override { return results[i]; }
  In give(int l, int c) override { return out_[c][l]; }
  void stage(int l, int c, int s) override { for (int i = 0; i < 3; i++) sta[c][i] = (sta[c][i] & ~((W)1 << l)) | (W)(s >> i & 1) << l; }
  void start(const Run *r, int n) override {
    lanes = n; for (int p = 0; p < 2; p++) { Sim &s = sim[p]; idle[p] = 0; memset(s.in, 0, sizeof s.in); s.restart(); for (int i = 0; i < 4; i++) { s.eval(0); s.clock(0); } mem[p]->start(image); run_[p] = 0; }
    for (auto &x : guard) x.start(); for (auto &x : count) x.start(); for (auto &x : chan) x.start(); for (auto &x : depo) x.start(); memset(to, 0, sizeof to); memset(ink, 0, sizeof ink); memset(sta, 0, sizeof sta); memset(cq, 0, sizeof cq); memset(cell, 0, sizeof cell); memset(inx, 0, sizeof inx); memset(now, 0, sizeof now);
    SHADOW(for (auto &x : og) x.start(); for (auto &x : os) x.start(); for (auto &x : ok) x.start(); for (auto &x : od) x.start();)
    walking = save_ = 0; clr = ~(W)0;  // power on: the guardians look at everything once
    for (int l = 0; l < n; l++) { lane[l] = Lane(); lane[l].o = r[l].o; lane[l].second = r[l].p; for (const Outer *o : {&r[l].o, &r[l].p}) {
        if (o->kind == 8 || o->kind == 9) { const int how = o->kind == 8 ? 0 : 2 + o->d; if (o->a == 0) guard[o->c].fault(o->b, l, how, o->cycle); if (o->a == 1) for (auto &x : count) x.fault(o->b, l, how | (o->c << 4), o->cycle); if (o->a == 2) chan[o->c].fault(o->b, l, how, o->cycle); if (o->a == 3) depo[o->c].fault(o->b, l, how, o->cycle); }
        if (o->kind >= 20) { Guasto2 &g = mem[o->c / 100]->f[l]; g.kind = o->kind; g.cycle = o->cycle; g.bank = o->a; g.row = o->b; g.bit = o->c % 100; g.value = o->d; } } }
    for (auto &x : count) for (auto &h : x.hits) { h.unit = h.how >> 4; h.how &= 15; }
  }
  void look(int l, bool run, int fin, int exc, const int arr[2], bool walk, int time) override {
    Lane &q = lane[l]; const W b = (W)1 << l; q.time = now[l] = time; q.alive = true;
    if (exc != q.exc || (exc && (fin & 1) != (q.fin & 1))) q.hold = 4;
    q.exc = exc; q.fin = fin; const bool held = q.hold; if (q.hold) q.hold--;
    walking = walk ? walking | b : walking & ~b; bool any = false;
    for (int p = 0; p < 2; p++) { q.unit[p] = arr[p]; q.side[p].base = run && !held && !(fin >> p & 1) && !(p && exc && !(fin & 1)); any |= q.side[p].base; for (int c = 0; c < 3; c++) to[p][c] = arr[p] == c && !(p && arr[0] == c) ? to[p][c] | b : to[p][c] & ~b; }
    q.used += any;
  }
  static void put(Motore &m, const Rete &r, const char *n, const W *w) { const auto &v = r.at(n); for (size_t i = 0; i < v.size(); i++) m.v[v[i]] = w[i]; auto t = r.twin.find(n); if (t != r.twin.end()) for (size_t i = 0; i < t->second.size(); i++) m.v[t->second[i]] = w[i]; }
  static void one(Motore &m, const Rete &r, const char *n, W w) { put(m, r, n, &w); }
  static W get(const Motore &m, const Rete &r, const char *n, int i = 0) { return m.v[r.at(n)[i]]; }
  static uint32_t word(const Sim &s, int first, int n, int l) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= uint32_t(s.out[first + i] >> l & 1) << i; return v; }
  static uint32_t bits(const Motore &m, const std::vector<int> &p, int l) { uint32_t v = 0; for (size_t i = 0; i < p.size() && i < 32; i++) v |= uint32_t(m.v[p[i]] >> l & 1) << i; return v; }
  static void clean(const W *d, W *c) { static const uint32_t m[7] = {0x2606BD25, 0xDEBA8050, 0x413D89AA, 0x31234ED1, 0xC2C1323B, 0x2DCC624C, 0x98505586}; for (int k = 0; k < 7; k++) { c[k] = 0; for (uint32_t v = m[k]; v; v &= v - 1) c[k] ^= d[__builtin_ctz(v)]; } }
  void act(W open) override {
    const Rete &G = N.g, &S = N.s, &K = N.k, &D = N.d; bool on[3]; W prp[2][3][64], stop[2], busy[2], none[2];
    for (int p = 0; p < 2; p++) for (int k = 0; k < 3; k++) { memcpy(prp[p][k], mem[p]->pr[k], sizeof prp[p][k]); turn64(prp[p][k]); }
    // ---- the guardians: what they give before they hear the processors
    static const char *PR[3] = {"pr0", "pr1", "pr2"};
    for (int c = 0; c < 3; c++) {
      const W a = to[0][c] & open, b = to[1][c] & open; on[c] = a | b; if (!on[c]) continue; Motore &g = guard[c]; g.ready();
      for (int i = 0; i < G.inputs; i++) g.v[2 + i] = 0;
      auto join = [&](const char *n, const W *x, const W *y) { const auto &v = G.at(n); for (size_t i = 0; i < v.size(); i++) g.v[v[i]] = (x[i] & a) | (y[i] & b); };
      join("qa", mem[0]->qa, mem[1]->qa); join("qb", mem[0]->qb, mem[1]->qb); join("ql", mem[0]->ql, mem[1]->ql); join("rom", mem[0]->qrom, mem[1]->qrom); for (int k = 0; k < 3; k++) join(PR[k], prp[0][k], prp[1][k]);
      one(g, G, "clr", clr & (a | b)); one(g, G, "save", save_ & (a | b)); g.first();
    }
    auto from = [&](int p, const char *n, int i) { const int w = G.at(n)[i]; W r = 0; for (int c = 0; c < 3; c++) if (on[c]) r |= guard[c].v[w] & to[p][c]; return r; };
    for (int p = 0; p < 2; p++) {
      none[p] = ~(to[p][0] | to[p][1] | to[p][2]); busy[p] = from(p, "busy", 0) | none[p]; W base = 0; for (int l = 0; l < lanes; l++) if (lane[l].side[p].base) base |= (W)1 << l; run_[p] = base & open & ~busy[p] & ~clr; for (int l = 0; l < lanes; l++) lane[l].side[p].run = run_[p] >> l & 1;
      // ---- the counter answers the processor
      Motore &m = count[p]; W here = 0; for (int l = 0; l < lanes; l++) for (auto &h : m.hits) if (h.lane == l && lane[l].cpu(p) == h.unit) here |= (W)1 << l; m.ready(here);
      for (int i = 0; i < S.inputs; i++) m.v[2 + i] = 0;
      one(m, S, "who", p ? ~(W)0 : 0); one(m, S, "clr", ~run_[p]); one(m, S, "go", clr | save_); one(m, S, "cbusy", busy[p]); one(m, S, "cival", from(p, "ival", 0)); one(m, S, "cdval", from(p, "dval", 0)); one(m, S, "cdwe", from(p, "dwecho", 0));
      W w[39]; for (int i = 0; i < 39; i++) w[i] = from(p, "ird", i); put(m, S, "cird", w); for (int i = 0; i < 39; i++) w[i] = from(p, "drd", i); put(m, S, "cdrd", w); for (int i = 0; i < 4; i++) w[i] = from(p, "dbecho", i); put(m, S, "cbe", w); put(m, S, "inw", ink[p]); m.first();
      // ---- the processor
      const W run = run_[p]; Sim &sm = sim[p]; if (run || idle[p] <= 6) {
        idle[p] = run ? 0 : idle[p] + 1; sm.in[I_CORRECT] = 0; sm.in[I_IRV] = get(m, S, "irv") & run; sm.in[I_IERR] = get(m, S, "ierr") & run; sm.in[I_DRV] = get(m, S, "drv") & run; sm.in[I_DERR] = get(m, S, "derr") & run;
        for (int side = 0; side < 2; side++) { const auto &v = S.at(side ? "drd" : "ird"); const W valid = sm.in[side ? I_DRV : I_IRV]; const int data = side ? I_DRD : I_IRD, flip = side ? I_DFLIP : I_IFLIP; W c[7]; for (int i = 0; i < 32; i++) sm.in[data + i] = m.v[v[i]] & valid; clean(sm.in + data, c); for (int i = 0; i < 39; i++) sm.in[flip + i] = i < 32 ? 0 : (m.v[v[i]] & valid) ^ c[i - 32]; }
        bool touched = false;
        for (W z = run; z; z &= z - 1) { const int l = __builtin_ctzll(z); Lane &q = lane[l]; Side &h = q.side[p]; for (const Outer *o : {&q.o, &q.second}) if (o->kind && o->kind <= 7) {
            if (o->kind == 1 && o->c == p && !h.done && q.time >= o->cycle) { h.done = touched = true; upset(p, o->a, l, -1); }
            if (o->kind == 7 && !h.done && q.time >= o->cycle && (run_[!p] >> l & 1 || q.side[!p].done)) { h.done = touched = true; upset(p, o->a, l, -1); }
            if (o->kind == 2 && q.time >= o->cycle && q.cpu(p) == o->c) { touched = true; upset(p, o->a, l, o->b); } } }
        if (touched) sm.settle();
        sm.eval(run & 1);
        for (W z = run; z; z &= z - 1) { const int l = __builtin_ctzll(z); Side &h = lane[l].side[p]; for (uint32_t v : {word(sm, 0, O_IADDR, l), word(sm, O_IADDR, 32, l), word(sm, O_DADDR, 32, l), word(sm, O_WDATA, 32, l)}) h.trace = (h.trace ^ v) * 1099511628211ull; }
        m.unpin(); one(m, S, "ireq", sm.out[O_IREQ] & run); one(m, S, "dreq", sm.out[O_DREQ] & run); one(m, S, "dwe", sm.out[O_WE] & run); one(m, S, "minor", sm.out[O_BUS] & run);
        for (int i = 0; i < 32; i++) w[i] = sm.out[O_IADDR + i] & run; put(m, S, "iaddr", w); for (int i = 0; i < 32; i++) w[i] = sm.out[O_DADDR + i] & run; put(m, S, "daddr", w); for (int i = 0; i < 32; i++) w[i] = sm.out[O_WDATA + i] & run; put(m, S, "wdata", w); for (int i = 0; i < 4; i++) w[i] = sm.out[O_BE + i] & run; put(m, S, "be", w); sm.clock(run); }  // at once: the gates of Ibex keep their values only until the next eval
      m.whole();
    }
    // ---- the channels, one for each copy of the arbiter
    W a0[3], a1[3];
    for (int c = 0; c < 3; c++) {
      Motore &m = chan[c]; m.ready(); static const char *I[2][8] = {{"v0", "al0", "ok0", "nok0", "k0", "i0", "d0"}, {"v1", "al1", "ok1", "nok1", "k1", "i1", "d1"}}; static const char *O[3] = {"kind", "idx", "data"};
      for (int p = 0; p < 2; p++) { one(m, K, I[p][0], get(count[p], S, "v")); one(m, K, I[p][1], get(count[p], S, "alert")); one(m, K, I[p][2], from(p, "ok", 0)); one(m, K, I[p][3], from(p, "nok", 0) | none[p]); for (int k = 0; k < 3; k++) { const auto &x = K.at(I[p][4 + k]), &y = S.at(O[k]); for (size_t i = 0; i < x.size(); i++) m.v[x[i]] = count[p].v[y[i]]; } }
      m.roots(true); m.whole(); SHADOW(ok[c].step(m);) a0[c] = get(m, K, "ack", 0); a1[c] = get(m, K, "ack", 1); const auto &kd = K.at("kind"), &ix = K.at("idx"), &dt = K.at("data"); const W va = get(m, K, "valid"), al = get(m, K, "alert"), al2 = get(m, K, "alert2"), w1 = get(m, K, "walk"), w2 = get(m, K, "walk2");
      for (W z = open; z; z &= z - 1) { const int l = __builtin_ctzll(z); In &x = out_[c][l]; x = In(); x.valid = va >> l & 1; x.alert = al >> l & 1; x.alert2 = al2 >> l & 1; x.walk = w1 >> l & 1; x.walk2 = w2 >> l & 1; x.kind = bits(m, kd, l); x.idx = bits(m, ix, l); x.data = bits(m, dt, l); }
    }
    for (int p = 0; p < 2; p++) {  // the counter hears which value has left, the deposit writes what its channel gives
      Motore &m = count[p]; m.unpin(); put(m, S, "ack", p ? a1 : a0); m.whole(); Motore &d = depo[p]; d.ready(); const Motore &k = chan[p];
      one(d, D, "me", p ? ~(W)0 : 0); one(d, D, "clr", clr); one(d, D, "valid", get(k, K, "valid")); for (const char *n : {"kind", "idx", "data"}) { const auto &x = D.at(n), &y = K.at(n); for (size_t i = 0; i < x.size(); i++) d.v[x[i]] = k.v[y[i]]; } put(d, D, "st0", sta[0]); put(d, D, "st1", sta[1]); put(d, D, "st2", sta[2]); put(d, D, "q", cq[p]); d.roots(true); d.whole();
      const W we = get(d, D, "we") & open, en = get(d, D, "en") & open; for (W z = we | en; z; z &= z - 1) { const int l = __builtin_ctzll(z); if (we >> l & 1) { const auto &wd = D.at("wd"); uint64_t v = 0; for (int i = 0; i < 43; i++) v |= uint64_t(d.v[wd[i]] >> l & 1) << i; const int r = bits(d, D.at("wrow"), l); if (r < OUT) cell[p][l][r] = v; } if (en >> l & 1) { const uint64_t v = see(l, p, bits(d, D.at("row"), l)); for (int i = 0; i < 43; i++) cq[p][i] = (cq[p][i] & ~((W)1 << l)) | (W)(v >> i & 1) << l; } }
      // ---- the inputs of the programs: the second path has them inverted
      const auto &ii = S.at("inidx"); uint64_t t[64] = {}; for (int l = 0; l < lanes; l++) { const int i = bits(m, ii, l); const uint32_t v = i < int(inputs.size()) ? p ? ~inputs[i] : inputs[i] : 0; t[l] = intera(v, i); } Memoria::back(t, ink[p], 39);
    }
    // ---- the guardians and the memories
    static const char *J[10][2] = {{"ireq", "mireq"}, {"ia", "mia"}, {"ifo", "mif"}, {"dreq", "mdreq"}, {"dwe", "mwe"}, {"seal", "seal"}, {"dbe", "mbe"}, {"da", "mda"}, {"dfo", "mdf"}, {"dw", "mdw"}};
    for (int c = 0; c < 3; c++) if (on[c]) { Motore &g = guard[c]; const W a = to[0][c] & open, b = to[1][c] & open; g.unpin(); for (auto &j : J) { const auto &x = G.at(j[0]), &y = S.at(j[1]); for (size_t i = 0; i < x.size(); i++) g.v[x[i]] = (count[0].v[y[i]] & a & run_[0]) | (count[1].v[y[i]] & b & run_[1]); } one(g, G, "walk", walking & (a | b)); g.whole(); }
    for (int p = 0; p < 2; p++) { const int *w = N.wires.data(); const W m0 = to[p][0] & open, m1 = to[p][1] & open, m2 = to[p][2] & open; auto wire = [&](int k) { return (guard[0].v[w[k]] & m0) | (guard[1].v[w[k]] & m1) | (guard[2].v[w[k]] & m2); };
      static const bool count_uses = getenv("CONTA"); if (count_uses) { long t = 0, u = 0; for (int b = 0; b < 9; b++) { const W x = wire(Memoria::ENB + b) & wire(Memoria::WE + b); u += __builtin_popcountll(x); t += __builtin_popcountll(x & wire(Memoria::ENA + b)); } three_uses += t; two_on_b += u; }
      mem[p]->cycle(wire); }
    for (int c = 0; c < 3; c++) if (on[c]) { SHADOW(og[c].step(guard[c]);) guard[c].clock(); }
    for (int p = 0; p < 2; p++) { SHADOW(os[p].step(count[p]); od[p].step(depo[p]);) count[p].clock(); depo[p].clock(); }
    clr = save_ = 0; for (int l = 0; l < lanes; l++) if (open >> l & 1) { Lane &q = lane[l]; for (auto &x : mem) x->time(l, q.time); for (const Outer *o : {&q.o, &q.second}) if (o->kind == 5 && !q.hit && q.time >= o->cycle) { q.hit = true; cell[o->a][l][o->b] ^= 1ull << o->c; } }
    if (say) { static uint64_t last = ~0ull; const Lane &q = lane[0]; const In &x = out_[0][0]; uint64_t st = 0; for (int c = 0; c < 3; c++) for (size_t i = 0; i < G.regs.size(); i++) { int k; if (sscanf(G.reg_name[i].c_str(), "st[%d]", &k) == 1) st |= (guard[c].v[G.regs[i].first] & 1) << (4 * c + k); }
      int ar[2] = {3, 3}; for (int p = 0; p < 2; p++) for (int c = 0; c < 3; c++) if (to[p][c] & 1) ar[p] = c; const uint64_t key = st | (uint64_t)x.alert << 12 | (uint64_t)x.alert2 << 13 | (uint64_t)x.valid << 14 | (uint64_t)(ar[0] | ar[1] << 2) << 15 | (uint64_t)(run_[0] & 1) << 20 | (uint64_t)(run_[1] & 1) << 21 | (uint64_t)q.fin << 22 | (uint64_t)q.exc << 24;
      if (key != last || x.valid) printf("cycle %d guardians %llx %llx %llx arr %d %d run %d%d fin %d exc %d alert %d%d valid %d kind %d idx %d data %08x walk %d%d log %d %d\n", q.time, (unsigned long long)(st & 15), (unsigned long long)(st >> 4 & 15), (unsigned long long)(st >> 8), ar[0], ar[1], int(run_[0] & 1), int(run_[1] & 1), q.fin, q.exc, x.alert, x.alert2, x.valid, x.kind, x.idx, x.data, x.walk, x.walk2, int(mem[0]->voted(0) >> 10 & 511), int(mem[1]->voted(0) >> 10 & 511)); last = key; }
  }
#ifdef USE_VERILATOR
  static std::vector<std::pair<std::string, int>> names;
  void upset(int p, int i, int l, int value) { Verilated::threadContextp(&sim[p].ctx); if (!sim[p].flip(names[i].first, names[i].second, l, value)) { fprintf(stderr, "unknown register %s %d\n", names[i].first.c_str(), names[i].second); exit(2); } }
#else
  void upset(int p, int i, int l, int value) { const W m = (W)1 << l; W &s = sim[p].s[i]; if (value < 0) s ^= m; else if (value) s |= m; else s &= ~m; }
#endif
  uint64_t see(int l, int p, int r) const { if (r >= OUT) return 0; uint64_t v = cell[p][l][r]; for (const Outer *o : {&lane[l].o, &lane[l].second}) if (o->kind == 6 && o->a == p && o->b == r && lane[l].time >= o->cycle) v = o->d ? v | 1ull << o->c : v & ~(1ull << o->c); return v; }
  // The receiver reads both banks. A cell counts if its check bits fit and the arbiter has passed its stage; two that count must say the same.
  int given(int l, int i) override { uint32_t x[2]; bool good[2]; for (int p = 0; p < 2; p++) { const uint64_t v = see(l, p, i); const int t = v >> 39 & 7; good[p] = v >> 42 && t < lane[l].passed && sana(v & ((1ull << 39) - 1), p << 10 | 1 << 9 | t << 6 | i); x[p] = p ? ~uint32_t(v) : uint32_t(v); }
    if (good[0] && good[1] && x[0] != x[1]) return 0; if (good[0]) return x[0] == results[i] ? 1 : 2; if (good[1]) return x[1] == results[i] ? 1 : 2; return 0; }
  void orders(int l, bool s, bool restore, bool img) override {
    Lane &q = lane[l]; const W b = (W)1 << l; if (say) printf("cycle %d%s%s%s, worked %d\n", q.time, s ? " save" : "", restore ? " restore" : "", img ? " image" : "", q.used);
    if (s) { int u = q.used, seen = longest_stage; while (u > seen && !longest_stage.compare_exchange_weak(seen, u)) {} long k = std::max(mem[0]->voted(l) >> 10 & 511, mem[1]->voted(l) >> 10 & 511), z = longest_log; while (k > z && !longest_log.compare_exchange_weak(z, k)) {} q.passed++; save_ |= b; }
    if (s || restore) q.used = 0;
    if (restore) { clr |= b; if (img) { q.passed = 0; for (auto &m : mem) for (auto &p : m->pr) p[l] |= 1ull << 19; } }
  }
};
#ifdef USE_VERILATOR
std::vector<std::pair<std::string, int>> Board::names;
#endif
