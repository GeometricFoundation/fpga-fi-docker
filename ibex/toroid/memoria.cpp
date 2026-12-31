// The memory of one path with its guardian in gates, alone (simulated data only): random stages of loads and stores, commits and restores, compared
// with a plain copy kept outside. memoria <what> <batches> [seed]. what: 0 no fault, 1 gates and flip-flops hit once, 2 stuck for good, 20-29 faults of the memory.
#include "rete.h"
#include <atomic>
#include <mutex>
#include <thread>
struct Tally { long runs = 0, commits = 0, wrong_commit = 0, restores = 0, wrong_restore = 0, image = 0, stopped = 0, swapped = 0, moved = 0, silent = 0, refused = 0, longest = 0, three = 0, late = 0, bi[15] = {}, bs[15] = {}; };
struct Rng { uint64_t s; uint32_t operator()(uint32_t n) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return uint32_t((s * 0x2545F4914F6CDD1Dull >> 32) % n); } };
enum { BACK, WORK, SEAL, CLOSE };
int main(int argc, char **argv) {
  const int what = argc > 1 ? atoi(argv[1]) : 0, batches = argc > 2 ? atoi(argv[2]) : 1; const uint64_t seed = argc > 3 ? atoll(argv[3]) : 1; const int STAGES = 8; const bool show = argc > 4; const int dbg_b = argc > 6 ? atoi(argv[5]) : -1, dbg_l = argc > 6 ? atoi(argv[6]) : 0;
  const Rete net(getenv("SENZA_TORO") ? "custodeP.net" : "custode.net"); const std::vector<int> wires = Memoria::wires(net); std::vector<uint32_t> image(2048); { Rng r{12345}; for (int i = 0; i < 2048; i++) image[i] = i < 900 ? r(~0u) : 0; }
  Tally all; std::mutex lock; std::atomic<int> next{0};
  auto job = [&]() {
    Memoria *mem = new Memoria; Motore m; std::vector<int> none; m.set(net, none); int now[64], at_[64], node_[64]; m.now = now; Tally t;
    for (int batch; (batch = next++) < batches;) {
      Rng r{seed * 1000003 + batch * 7919 + 88172645463325252ull}; for (int i = 0; i < 20; i++) r(2);
      m.start(); mem->start(image); std::vector<uint32_t> gold[64], point[64]; int phase[64], left[64], stage[64], tries[64], wait[64]; bool over[64], dirty[64], swapped[64]; int want_i[64], want_d[64]; bool clr[64], img[64]; uint32_t expect_i[64], expect_d[64];
      for (int l = 0; l < 64; l++) { gold[l] = point[l] = image; phase[l] = BACK; left[l] = stage[l] = tries[l] = wait[l] = 0; over[l] = dirty[l] = swapped[l] = img[l] = false; want_i[l] = want_d[l] = -1; clr[l] = true; now[l] = 0; t.runs++;
        const int cycle = 700 + r(4000); at_[l] = cycle; node_[l] = 2 + r(net.nodes - 2); if (what == 1 || what == 2) m.fault(node_[l], l, what == 1 ? 0 : 2 + r(2), cycle);
        if (what >= 20) { Guasto2 &g = mem->f[l]; g.kind = what; g.cycle = cycle; g.bank = r(what >= 27 ? 13 : 15); g.row = r(256); g.bit = r(what == 25 ? 8 : 39); g.value = r(2); if (what == 28) { g.row = r(13); while (g.row == g.bank) g.row = r(13); } if (what == 29) g.row = 1 + r(20); } }
      auto same = [&](int l, const std::vector<uint32_t> &g) { const uint64_t pr = mem->voted(l); for (int i = 0; i < 2048; i++) { const int b = i >> 8, k = (pr >> 6 & 1) && int(pr >> 7 & 7) == b ? 8 : b; const uint64_t w = mem->read(l, k, i & 255); if (!sana(w, i) || uint32_t(w) != g[i]) return false; } return true; };
      auto fail = [&](int l) { t.refused++; tries[l]++; if (tries[l] == 1 && !swapped[l]) { swapped[l] = true; t.swapped++; m.hits.erase(std::remove_if(m.hits.begin(), m.hits.end(), [&](const Guasto &g) { return g.lane == l; }), m.hits.end()); } if (tries[l] == 7) { over[l] = true; t.stopped++; t.bs[mem->f[l].bank]++; if (show) printf("batch %d lane %d stopped, stage %d now %d fault %d node %d bank %d row %d bit %d value %d\n", batch, l, stage[l], now[l], at_[l], node_[l], mem->f[l].bank, mem->f[l].row, mem->f[l].bit, mem->f[l].value); return; } clr[l] = true; if (tries[l] >= 3) img[l] = true; phase[l] = BACK; wait[l] = 0; want_d[l] = want_i[l] = -1; };
      auto put = [&](const char *n, int i, int l, bool x) { m.v[net.at(n)[i]] |= (W64)x << l; };
      const auto &I_ = net.at("ia"), &IF = net.at("ifo"), &DA = net.at("da"), &DF = net.at("dfo"), &DW = net.at("dw"), &BE = net.at("dbe"), &QA = net.at("qa"), &QB = net.at("qb"), &QL = net.at("ql"), &ROM = net.at("rom"), &P0 = net.at("pr0"), &P1 = net.at("pr1"), &P2 = net.at("pr2"), &IRD = net.at("ird"), &DRD = net.at("drd"); const int BUSY = net.at("busy")[0], OK = net.at("ok")[0], NOK = net.at("nok")[0];
      for (int cycles = 0; cycles < 60000; cycles++) {
        bool alive = false; for (int l = 0; l < 64; l++) alive |= !over[l]; if (!alive) break;
        for (int i = 0; i < net.inputs; i++) m.v[2 + i] = 0;
        for (int l = 0; l < 64; l++) if (!over[l]) { const W64 b = (W64)1 << l;
          if (clr[l]) { put("clr", 0, l, true); clr[l] = false; if (img[l]) { for (auto &p : mem->pr) p[l] |= 1ull << 19; } continue; }
          if (phase[l] == WORK && want_d[l] < 0 && want_i[l] < 0) {}
          if (phase[l] == WORK) {
            if (r(2)) { const int a = r(2048); put("ireq", 0, l, true); for (int i = 0; i < 11; i++) if (a >> i & 1) m.v[I_[i]] |= b; const int f = int(piega(a)); for (int i = 0; i < 7; i++) if (f >> i & 1) m.v[IF[i]] |= b; want_i[l] = a; expect_i[l] = gold[l][a]; } else want_i[l] = -1;
            if (r(3)) { const int a = r(4) ? 1024 + r(64) : r(2048); const bool we = left[l] && r(2); put("dreq", 0, l, true); for (int i = 0; i < 11; i++) if (a >> i & 1) m.v[DA[i]] |= b; const int f = int(piega(a)); for (int i = 0; i < 7; i++) if (f >> i & 1) m.v[DF[i]] |= b; want_d[l] = a;
              if (we) { left[l]--; const int be = r(3) ? 15 : 1 + r(15); const uint32_t d = r(~0u); const uint64_t w = d | codice(d) << 32; put("dwe", 0, l, true); for (int i = 0; i < 4; i++) if (be >> i & 1) m.v[BE[i]] |= b; for (int i = 0; i < 39; i++) if (w >> i & 1) m.v[DW[i]] |= b; uint32_t mask = 0; for (int i = 0; i < 4; i++) if (be >> i & 1) mask |= 255u << 8 * i; gold[l][a] = (gold[l][a] & ~mask) | (d & mask); want_d[l] = -1; }
            } else want_d[l] = -1; }
          if (phase[l] == SEAL) put("seal", 0, l, true);
          if (phase[l] == CLOSE) put("walk", 0, l, true); }
        // the order to save comes when the walk has closed: seen in the cycle before
        for (int l = 0; l < 64; l++) if (dirty[l]) { put("save", 0, l, true); m.v[net.at("walk")[0]] &= ~((W64)1 << l); }
        for (int i = 0; i < 507; i++) m.v[QA[i]] = mem->qa[i]; for (int i = 0; i < 351; i++) m.v[QB[i]] = mem->qb[i]; for (int i = 0; i < 114; i++) m.v[QL[i]] = mem->ql[i]; for (int i = 0; i < 39; i++) m.v[ROM[i]] = mem->qrom[i];
        for (int i = 0; i < 64; i++) { W64 a = 0, b = 0, c = 0; for (int l = 0; l < 64; l++) { a |= (W64)(mem->pr[0][l] >> i & 1) << l; b |= (W64)(mem->pr[1][l] >> i & 1) << l; c |= (W64)(mem->pr[2][l] >> i & 1) << l; } m.v[P0[i]] = a; m.v[P1[i]] = b; m.v[P2[i]] = c; }
        static thread_local int pend_i[64], pend_d[64]; static thread_local uint32_t val_i[64], val_d[64]; if (!cycles) for (int l = 0; l < 64; l++) pend_i[l] = pend_d[l] = -1;
        m.ready(); m.roots(true); m.whole();
        { W64 t1 = 0; for (int b = 0; b < 8; b++) t1 |= m.v[wires[Memoria::ENA + b]] & m.v[wires[Memoria::ENB + b]] & m.v[wires[Memoria::WE + b]]; t.three += __builtin_popcountll(t1); }
        mem->cycle([&](int k) { return m.v[wires[k]]; });
        const W64 busy = m.v[BUSY], ok = m.v[OK], nok = m.v[NOK]; W64 ir[64] = {}, dr[64] = {}; for (int i = 0; i < 39; i++) { ir[i] = m.v[IRD[i]]; dr[i] = m.v[DRD[i]]; } turn64(ir); turn64(dr);
        m.clock();
        if (batch == dbg_b) { static int old = -1; int st = 0, fx = 0, sn = 0, wp = 0, mv = 0; for (size_t i = 0; i < net.regs.size(); i++) { const int x = m.v[net.regs[i].first] >> dbg_l & 1; int k; const char *q = net.reg_name[i].c_str(); if (sscanf(q, "st[%d]", &k) == 1) st |= x << k; if (sscanf(q, "fixed[%d]", &k) == 1) fx |= x << k; if (sscanf(q, "seen[%d]", &k) == 1) sn |= x << k; if (sscanf(q, "wiped[%d]", &k) == 1) wp |= x << k; }
          mv = mem->voted(dbg_l) >> 6 & 15; if (st != old && !(st >= 4 && st <= 6 && old >= 4 && old <= 6)) { printf("now %d state %d fixed %02x seen %02x wiped %02x moved %x phase %d\n", now[dbg_l], st, fx, sn, wp, mv, phase[dbg_l]); old = st; } }
        for (int l = 0; l < 64; l++) if (!over[l]) { now[l]++; mem->time(l, now[l]); wait[l]++; const bool saved = dirty[l]; dirty[l] = false;
          auto bad = [&](W64 w, uint32_t e) { const uint32_t d = uint32_t(w); if (codice(d) != (w >> 32 & 127)) return true; if (d != e) t.silent++; return false; };
          if (phase[l] == WORK && ((pend_i[l] >= 0 && bad(ir[l], val_i[l])) || (pend_d[l] >= 0 && bad(dr[l], val_d[l])))) { fail(l); pend_i[l] = pend_d[l] = -1; continue; }
          pend_i[l] = phase[l] == WORK ? want_i[l] : -1; pend_d[l] = phase[l] == WORK ? want_d[l] : -1; if (pend_i[l] >= 0) val_i[l] = expect_i[l]; if (pend_d[l] >= 0) val_d[l] = gold[l][pend_d[l]];
          if (saved) { stage[l]++; tries[l] = 0; if (stage[l] == STAGES) { over[l] = true; if (mem->voted(l) >> 6 & 1) t.moved++; continue; } phase[l] = WORK; left[l] = 5 + r(180); wait[l] = 0; continue; }
          switch (phase[l]) {
            case BACK: if (wait[l] > 2 && !(busy >> l & 1)) { t.restores++; if (wait[l] > t.longest) t.longest = wait[l]; if (show && !what && l == 0) printf("lane 0: restored in %d cycles\n", wait[l]);
                if (same(l, point[l])) gold[l] = point[l]; else if (same(l, image)) { t.image++; t.bi[mem->f[l].bank]++; if (show) printf("image: batch %d lane %d stage %d now %d fault %d bank %d\n", batch, l, stage[l], now[l], at_[l], mem->f[l].bank); gold[l] = point[l] = image; stage[l] = 0; } else if (what && now[l] >= at_[l] && now[l] - at_[l] <= wait[l] + 2) { t.late++; gold[l] = point[l]; } else { t.wrong_restore++; if (show) printf("batch %d lane %d wrong after a restore, stage %d now %d fault %d node %d bank %d row %d bit %d value %d\n", batch, l, stage[l], now[l], at_[l], node_[l], mem->f[l].bank, mem->f[l].row, mem->f[l].bit, mem->f[l].value); over[l] = true; break; }
                img[l] = false; phase[l] = WORK; left[l] = 5 + r(180); wait[l] = 0; } else if (wait[l] > 9000) fail(l); break;
            case WORK: if (!left[l] && !r(8)) { phase[l] = SEAL; wait[l] = 0; } break;
            case SEAL: phase[l] = CLOSE; wait[l] = 0; break;
            case CLOSE: if (wait[l] >= 270) { const bool good = (ok >> l & 1) && !(nok >> l & 1); if (show && !what && l == 0) printf("lane 0: stage %d closes: %d, memory right: %d\n", stage[l], good, same(l, gold[l]));
                if (!good) fail(l); else if (r(5) == 0) { clr[l] = true; phase[l] = BACK; wait[l] = 0; } else { t.commits++; if (!same(l, gold[l]) && what && now[l] >= at_[l] && now[l] - at_[l] <= wait[l] + 2) t.late++; else if (!same(l, gold[l])) { t.wrong_commit++; if (show) printf("batch %d lane %d wrong commit, stage %d now %d fault %d node %d bank %d row %d bit %d value %d\n", batch, l, stage[l], now[l], at_[l], node_[l], mem->f[l].bank, mem->f[l].row, mem->f[l].bit, mem->f[l].value); over[l] = true; break; } point[l] = gold[l]; dirty[l] = true; } }
          } }
      }
      for (int l = 0; l < 64; l++) if (!over[l]) t.stopped++;
    }
    std::lock_guard<std::mutex> g(lock); long *a = &all.runs; const long *b = &t.runs; const long big = std::max(all.longest, t.longest); for (size_t i = 0; i < sizeof(Tally) / sizeof(long); i++) a[i] += b[i]; all.longest = big; delete mem;
  };
  std::vector<std::thread> pool; for (int i = 0; i < std::min(batches, 12); i++) pool.emplace_back(job); for (auto &x : pool) x.join();
  printf("what %d: %ld runs, %ld commits (%ld wrong), %ld restores (%ld wrong, %ld from the program image, longest %ld cycles), refused %ld, stopped %ld, guardian changed %ld, bank moved %ld, silent wrong loads %ld, three uses of a bank %ld\n", what, all.runs, all.commits, all.wrong_commit, all.restores, all.wrong_restore, all.image, all.longest, all.refused, all.stopped, all.swapped, all.moved, all.silent, all.three); printf("   arrived while closing %ld; program image by bank:", all.late); for (long x : all.bi) printf(" %ld", x); printf("; stopped by bank:"); for (long x : all.bs) printf(" %ld", x); puts("");
}
