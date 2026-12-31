// Circuits around the arbiter, in gates (simulated data only). All words are 39 bits: 32 data and 7 check bits (the code of Ibex, without
// its constant). In memory the check bits are also mixed with the place of the word ("fold"): a word read from another place does not fit.
//
// The torus: 8 banks of 256 words and one row that does not exist (always 0), 257 rows, a prime. P closes every row, Q every wrapped
// diagonal (row + bank mod 257). During a stage nobody touches P and Q: together they are the restore point, and a short log keeps
// the old values. Any two lost banks can be rebuilt, following one closed line.
`default_nettype none
module enc(input wire [31:0] d, output wire [6:0] c);
  assign c = {^(d & 32'h98505586), ^(d & 32'h2DCC624C), ^(d & 32'hC2C1323B), ^(d & 32'h31234ED1), ^(d & 32'h413D89AA), ^(d & 32'hDEBA8050), ^(d & 32'h2606BD25)};
endmodule
module synd(input wire [38:0] w, output wire [6:0] s); wire [6:0] c; enc e(w[31:0], c); assign s = c ^ w[38:32]; endmodule
// Even columns for the bits of the place, so that they never look like one wrong bit; an odd constant, so that zeros never fit.
module fold(input wire [14:0] a, output wire [6:0] f);
  assign f = 7'h07 ^ ({7{a[0]}} & 7'h03) ^ ({7{a[1]}} & 7'h05) ^ ({7{a[2]}} & 7'h09) ^ ({7{a[3]}} & 7'h11) ^ ({7{a[4]}} & 7'h21) ^ ({7{a[5]}} & 7'h41) ^ ({7{a[6]}} & 7'h06)
    ^ ({7{a[7]}} & 7'h0A) ^ ({7{a[8]}} & 7'h12) ^ ({7{a[9]}} & 7'h22) ^ ({7{a[10]}} & 7'h42) ^ ({7{a[11]}} & 7'h0C) ^ ({7{a[12]}} & 7'h14) ^ ({7{a[13]}} & 7'h24) ^ ({7{a[14]}} & 7'h44);
endmodule
// The log keeps an address and the old word; seven more bits say address, number and attempt.
module tag(input wire [10:0] a, input wire [7:0] n, input wire [3:0] g, output wire [6:0] f);
  wire [6:0] x, y; fold p({4'd0, a}, x);
  assign y = ({7{n[0]}} & 7'h18) ^ ({7{n[1]}} & 7'h28) ^ ({7{n[2]}} & 7'h48) ^ ({7{n[3]}} & 7'h30) ^ ({7{n[4]}} & 7'h50) ^ ({7{n[5]}} & 7'h60) ^ ({7{n[6]}} & 7'h0F) ^ ({7{n[7]}} & 7'h17)
    ^ ({7{g[0]}} & 7'h27) ^ ({7{g[1]}} & 7'h47) ^ ({7{g[2]}} & 7'h1B) ^ ({7{g[3]}} & 7'h2B);
  assign f = x ^ y;
endmodule

module custode #(parameter TORO = 1)(input wire clk, clr, walk, save,
  input wire ireq, input wire [10:0] ia, input wire [6:0] ifo, input wire dreq, dwe, seal, input wire [3:0] dbe, input wire [10:0] da, input wire [6:0] dfo, input wire [38:0] dw,
  input wire [63:0] pr0, pr1, pr2,
  input wire [506:0] qa,       // port A of 13 banks: 0-7 data, 8 spare, 9 10 P, 11 12 Q
  input wire [350:0] qb,       // port B of the 9 data banks
  input wire [113:0] ql, input wire [38:0] rom,
  output reg [12:0] ena, output reg [71:0] rowa, output reg [8:0] rowp, rowq, output wire [8:0] enb, output wire [7:0] rowb,
  output reg [8:0] we, output reg [7:0] wrow, output wire [38:0] wd, output reg [3:0] wer, output reg [8:0] wrowp, wrowq, output wire [38:0] wdpf, wdqf,
  output reg enl, output reg [7:0] rl, output wire wel, output wire [7:0] wrl, output wire [56:0] wdl, output wire [10:0] romrow,
  output wire [38:0] ird, drd, output wire ival, dval, dwecho, output wire [3:0] dbecho, output wire busy, output reg ok, nok, output reg prwe, output wire prws, output wire [63:0] prd);
  localparam RUN = 0, UNDO = 1, TEST = 2, PASS = 3, DIAG = 4, CHAIN = 5, SEEK = 6, LOAD = 7, WAIT = 8, NEXT = 9, WIPE = 10;
  wire [63:0] pr = (pr0 & pr1) | (pr2 & (pr0 | pr1));
  wire [1:0] ep = pr[1:0]; wire [3:0] gen = pr[5:2]; wire mv = pr[6]; wire [2:0] mb = pr[9:7]; wire [8:0] cnt = pr[18:10]; wire img = pr[19]; wire [38:0] S0 = pr[58:20]; wire [2:0] qb_ = pr[61:59]; wire qs = pr[62], qc = pr[63]; reg told;  // qb_: the bank that spoiled the last attempt
  wire [1:0] ep1 = ep + 2'd1;
  reg [3:0] st; reg [8:0] n; reg v1; reg [8:0] n1; reg build, commit, sealed, hard, badp, badq; reg [2:0] tries; reg [7:0] fixed, fixnow, seen; reg taint; reg [2:0] last; reg loaded; reg [6:0] keep; reg [7:0] again, wiped, wm; reg [39:0] many;
  reg [8:0] d; reg ph; reg [2:0] sk; reg [38:0] want; reg [8:0] cr;
  reg iq, dq, dwq; reg [2:0] ibk; reg [6:0] ifq, dfq; reg [3:0] dbq; reg [10:0] daq; reg [38:0] dwr;
  reg [38:0] S, sum; reg [272:0] pipe;
  assign busy = !(st == RUN || (st == PASS && commit) || st == WAIT);
  // ---- the bank that stands in for a broken one
  wire [7:0] away; genvar g; integer i;
  generate for (g = 0; g < 8; g = g + 1) begin : ms assign away[g] = mv && mb == g; end endgenerate
  // ---- rows that are read, each bank its own
  function [8:0] minus(input [8:0] x, input [3:0] k); reg [9:0] y; begin y = {1'b0, x} - {6'd0, k}; minus = y[9] ? y[8:0] + 9'd257 : y[8:0]; end endfunction
  wire [8:0] line = n < 9'd7 ? n + 9'd250 : n - 9'd7, line1 = n1 < 9'd7 ? n1 + 9'd250 : n1 - 9'd7;
  wire [8:0] near = minus(d, {1'b0, sk});  // the row of the diagonal d in bank sk
  reg [71:0] rw; reg [7:0] real_;  // row of each bank now looked at (one bit more: the row that does not exist)
  wire diag = st == DIAG; wire [8:0] same = st == PASS ? line1 : st == CHAIN ? cr : st == SEEK ? near : 9'd0;
  reg [8:0] rr;
  always @* for (i = 0; i < 8; i = i + 1) begin rr = diag ? minus(d, i[3:0]) : same; rw[9*i +: 9] = rr; real_[i] = !rr[8]; end
  // ---- what comes from port A, without the fold
  wire [311:0] x; wire [55:0] s; wire [7:0] er; wire [311:0] raw;
  generate for (g = 0; g < 8; g = g + 1) begin : in
    wire [6:0] f; fold o({4'd0, g[2:0], rw[9*g +: 8]}, f);
    assign raw[39*g +: 39] = away[g] ? qa[39*8 +: 39] : qa[39*g +: 39];
    assign x[39*g +: 39] = (raw[39*g +: 39] ^ {f, 32'd0}) & {39{real_[g]}};
    synd y(x[39*g +: 39], s[7*g +: 7]); assign er[g] = |s[7*g +: 7];
  end endgenerate
  wire [8:0] rp = same, rq = diag ? d : line1; wire [6:0] fp, fq;
  fold o1({1'b0, 1'b1, ep, 2'b00, 1'b0, rp[7:0]}, fp); fold o2({1'b1, 1'b1, ep, 2'b00, rq}, fq);
  wire [38:0] P = ((ep[0] ? qa[39*10 +: 39] : qa[39*9 +: 39]) ^ {fp, 32'd0}) & {39{!rp[8]}}, Q = (ep[0] ? qa[39*12 +: 39] : qa[39*11 +: 39]) ^ {fq, 32'd0};
  wire [6:0] sp, sq; synd y1(P, sp); synd y2(Q, sq); reg [4:0] cp, cq; reg nop, noq; wire ep_ = |sp || nop, eq_ = |sq || noq || !TORO;  // rings that are nearly all broken are not heard at all
  wire [38:0] X = x[0 +: 39] ^ x[39 +: 39] ^ x[78 +: 39] ^ x[117 +: 39] ^ x[156 +: 39] ^ x[195 +: 39] ^ x[234 +: 39] ^ x[273 +: 39];
  wire [38:0] T = X ^ (diag ? Q : P);          // 0 when the line closes
  wire none = er == 0, one = !none && (er & (er - 8'd1)) == 0, badring = diag ? eq_ : ep_, open_ = none && !badring && T != 0;
  wire hit = st == SEEK && none && !ep_ && T == want;
  wire mend = one && !badring && (st == PASS ? !(commit || build) && v1 && n1 >= 7 : (diag || st == CHAIN) && ph);
  wire [7:0] who = st == SEEK ? 8'd1 << sk : st == TEST ? 8'd1 << n[4:2] : er;
  wire [38:0] pick = (({39{who[0]}} & x[0 +: 39]) ^ ({39{who[1]}} & x[39 +: 39]) ^ ({39{who[2]}} & x[78 +: 39]) ^ ({39{who[3]}} & x[117 +: 39]) ^ ({39{who[4]}} & x[156 +: 39]) ^ ({39{who[5]}} & x[195 +: 39]) ^ ({39{who[6]}} & x[234 +: 39]) ^ ({39{who[7]}} & x[273 +: 39])), put_ = T ^ pick; wire [6:0] ps; synd y9(pick, ps);
  reg [8:0] mrow; reg [2:0] mbank; always @* begin mrow = 0; mbank = 0; for (i = 0; i < 8; i = i + 1) if (who[i]) begin mrow = mrow | rw[9*i +: 9]; mbank = mbank | i[2:0]; end end
  // ---- closing the diagonals while rows pass: seven steps before the start bring the end of the memory round to its beginning
  wire [38:0] D = pipe[0 +: 39] ^ x[0 +: 39]; always @(posedge clk) pipe <= {x[273 +: 39], pipe[272:234] ^ x[234 +: 39], pipe[233:195] ^ x[195 +: 39], pipe[194:156] ^ x[156 +: 39], pipe[155:117] ^ x[117 +: 39], pipe[116:78] ^ x[78 +: 39], pipe[77:39] ^ x[39 +: 39]};
  wire [38:0] TQ = D ^ Q;
  // ---- the sum in which every word has a weight of its own: weight (a^3 + 1)^bank a^(255 - row), field of 2^39, a^39 = a^4 + 1; all 2048 differ

  wire [38:0] sum1; mul1 u8(sum, sum1); wire [351:0] rr_; assign rr_[273 +: 39] = x[273 +: 39];
  generate for (g = 0; g < 7; g = g + 1) begin : ho wire [38:0] y; mulb1 u(rr_[39*g + 39 +: 39], y); assign rr_[39*g +: 39] = x[39*g +: 39] ^ y; end endgenerate
  wire [38:0] R = rr_[38:0];
  // ---- loads and stores of the processor
  wire [38:0] iw, ow; wire [2:0] dbk = daq[10:8]; reg [38:0] ir, dr, dq_;
  always @* begin ir = 0; dq_ = 0; for (i = 0; i < 8; i = i + 1) begin if (ibk == i) ir = ir | raw[39*i +: 39]; if (dbk == i) dq_ = dq_ | qb[39*i +: 39]; end dr = mv && mb == dbk ? qb[39*8 +: 39] : dq_; end
  assign ird = (ir ^ {ifq, 32'd0}) & {39{iq}}, drd = (dr ^ {dfq, 32'd0}) & {39{dq && !dwq}}; assign ival = iq, dval = dq, dwecho = dwq, dbecho = dbq & {4{dq}};
  wire [38:0] old = dr ^ {dfq, 32'd0}; wire [6:0] so, sw, en; synd y3(old, so); synd y4(dwr, sw);
  wire [31:0] merged = {dbq[3] ? dwr[31:24] : old[31:24], dbq[2] ? dwr[23:16] : old[23:16], dbq[1] ? dwr[15:8] : old[15:8], dbq[0] ? dwr[7:0] : old[7:0]};
  wire [31:0] msk = {{8{dbq[3]}}, {8{dbq[2]}}, {8{dbq[1]}}, {8{dbq[0]}}}; wire [6:0] en1, en2; enc y5(dwr[31:0] & msk, en1); enc y10(old[31:0] & ~msk, en2); assign en = en1 ^ en2;  // the check bits do not come from the word just put together
  wire [38:0] fresh = {en ^ sw ^ (&dbq ? 7'd0 : so), merged};  // a wrong old word cannot become right by writing a part of it
  wire asked = st == RUN && dq && dwq && !sealed, store = asked && !cnt[8] && !clr; reg full;
  wire [6:0] f1; wire [38:0] dl = st == LOAD ? rom ^ {f1, 32'd0} : old ^ fresh;  // a loaded word counts as a store on nothing
  wire [10:0] pw = {daq[10:8], ~daq[7:0]};
  wire [38:0] g0, h0; mul1 q0(dl, g0); assign h0 = pw[0] ? g0 : dl;
  wire [38:0] g1, h1; mul2 q1(h0, g1); assign h1 = pw[1] ? g1 : h0;
  wire [38:0] g2, h2; mul4 q2(h1, g2); assign h2 = pw[2] ? g2 : h1;
  wire [38:0] g3, h3; mul8 q3(h2, g3); assign h3 = pw[3] ? g3 : h2;
  wire [38:0] g4, h4; mul16 q4(h3, g4); assign h4 = pw[4] ? g4 : h3;
  wire [38:0] g5, h5; mul32 q5(h4, g5); assign h5 = pw[5] ? g5 : h4;
  wire [38:0] g6, h6; mul64 q6(h5, g6); assign h6 = pw[6] ? g6 : h5;
  wire [38:0] g7, h7; mul128 q7(h6, g7); assign h7 = pw[7] ? g7 : h6;
  wire [38:0] g8, h8; mulb1 q8(h7, g8); assign h8 = pw[8] ? g8 : h7;
  wire [38:0] g9, h9; mulb2 q9(h8, g9); assign h9 = pw[9] ? g9 : h8;
  wire [38:0] g10, h10; mulb4 q10(h9, g10); assign h10 = pw[10] ? g10 : h9;
  wire [38:0] wx = h10;
  assign wel = store, wrl = cnt[7:0]; wire [6:0] tw, tr; tag t1(daq, cnt[7:0], gen, tw); assign wdl = {tw, daq, old ^ {dfq, 32'd0}};
  // ---- going back: the log from its end
  wire [6:0] tr2, lf, lf2, ls, ls2; tag t2(ql[49:39], n1[7:0], gen, tr); tag t3(ql[106:96], n1[7:0], gen, tr2); fold o3({4'd0, ql[49:39]}, lf); fold o6({4'd0, ql[106:96]}, lf2); synd y6(ql[38:0] ^ {lf, 32'd0}, ls); synd y7(ql[95:57] ^ {lf2, 32'd0}, ls2);
  wire l1 = tr == ql[56:50], l2 = tr2 == ql[113:107], second = !(l1 && ls == 0) && l2 && (ls2 == 0 || !l1); wire [56:0] qx = second ? ql[113:57] : ql[56:0]; wire [10:0] la = qx[49:39]; wire lgood = l1 || l2;  // a bad old word goes back as it is: the rings mend it
  assign rowb = da[7:0]; assign enb[7:0] = {8{dreq}} & (8'd1 << da[10:8]) & ~away; assign enb[8] = dreq && mv && da[10:8] == mb;
  assign romrow = {sk, n[7:0]};
  reg [7:0] wl; reg [38:0] one_; wire [38:0] wdp = X, wdq = D;  // writes by logical bank
  always @* begin
    ena = 0; rowa = 0; rowp = 0; rowq = 0; enl = 0; rl = n[7:0]; wl = 0; one_ = put_; wrow = mrow[7:0]; wer = 0; wrowp = line1; wrowq = line1;
    case (st)
      RUN: begin ena[7:0] = {8{ireq}} & (8'd1 << ia[10:8]) & ~away; ena[8] = ireq && mv && ia[10:8] == mb; for (i = 0; i < 9; i = i + 1) if (i < 8) rowa[9*i +: 9] = {1'b0, ia[7:0]};
        if (store) begin wl = 8'd1 << dbk; wrow = daq[7:0]; one_ = fresh ^ {dfq, 32'd0}; end end
      UNDO: begin enl = !n[8]; if (v1 && lgood) begin wl = 8'd1 << la[10:8]; wrow = la[7:0]; one_ = qx[38:0]; end end
      TEST: begin ena[8:0] = {9{!n[0]}}; one_ = ~pick; if (n[0]) wl = who; end
      PASS: begin ena = {13{n < 264}}; for (i = 0; i < 8; i = i + 1) rowa[9*i +: 9] = line; rowp = line; rowq = line; if (mend) wl = who;
        if ((build || commit) && v1 && n1 >= 7) begin wer = ep1[0] ? {1'b1, 1'b0, !line1[8], 1'b0} : {1'b0, 1'b1, 1'b0, !line1[8]}; end end
      DIAG, CHAIN, SEEK: begin ena = {13{1'b1}}; rowa = rw; rowp = rp; rowq = d; if (mend || (hit && ph)) wl = who; end
      WIPE: begin wl = wm; wrow = n[7:0]; one_ = 0; end
      LOAD: begin one_ = rom; wrow = daq[7:0]; if (v1) wl = 8'd1 << dbk; end
      default: ;
    endcase
  end
  wire [6:0] np, nq; fold o4({1'b0, 1'b1, ep1, 2'b00, 1'b0, wrowp[7:0]}, np); fold o5({1'b1, 1'b1, ep1, 2'b00, wrowq}, nq);
  wire fix_ = mend || (hit && ph) || st == TEST; fold o7(st == LOAD ? {4'd0, daq} : {4'd0, mbank, mrow[7:0]}, f1); assign wd = one_ ^ {f1 & {7{fix_}}, 32'd0};
  always @* begin we[7:0] = wl & ~away; we[8] = |(wl & away); end
  // ring words leave with their fold
  assign wdpf = wdp ^ {np, 32'd0}, wdqf = wdq ^ {nq, 32'd0};
  // ---- registers that stay with the path (three copies outside)
  wire end_pass = st == PASS && n == 265; reg holes, open; wire clean = !holes && sum == S0;
  wire [7:0] still = fixed & (seen | again), heavy = {many[39], many[34], many[29], many[24], many[19], many[14], many[9], many[4]}; wire [7:0] hv = heavy & (heavy - 8'd1); wire three = (hv & (hv - 8'd1)) != 0; wire [6:0] sk1; wire [7:0] lost_ = again | (who & {8{n[1:0] == 3 && (ps ^ keep) != sk1}}); synd y8(39'h7FFFFFFFFF, sk1);  // every bit of row 0 was turned: any wire that did not follow shows
  wire [7:0] sick = st == TEST ? lost_ | (qc ? 8'd1 << qb_ : 8'd0) : build ? seen : |still ? still : heavy; reg [2:0] sb; always @* begin sb = 0; for (i = 7; i >= 0; i = i - 1) if (sick[i]) sb = i[2:0]; end
  // a bank that spoils two attempts in a row, also with words that this stage writes, gives way
  wire spoil = !told && ((st == RUN && dq && so != 0 && !(dwq && &dbq)) || (end_pass && commit && holes)); wire [7:0] sp8 = st == RUN ? 8'd1 << dbk : seen; reg [2:0] spb; always @* begin spb = 0; for (i = 7; i >= 0; i = i - 1) if (sp8[i]) spb = i[2:0]; end reg [4:0] prq;
  wire swap = !mv && |sick && ((st == TEST && n == 31) || (end_pass && !commit && (build ? loaded && holes : !clean)));
  assign prws = st == NEXT || (save && st == WAIT); reg [19:0] prd0; assign prd = {prq, S, prd0};  // the sum has a write order of its own
  always @* begin
    prwe = 0; prd0 = pr[19:0]; prq = {qc, qs, qb_}; if (spoil) begin prwe = 1; prq = qs && sp8[qb_] ? {2'b11, qb_} : {2'b01, spb}; end
    if (store) begin prwe = 1; prd0[18:10] = cnt + 9'd1; end
    if (swap) begin prwe = 1; prd0[6] = 1; prd0[9:7] = sb; prq = 0; end
    if (st == NEXT) begin prwe = 1; prd0[5:2] = gen + 4'd1; prd0[18:10] = 0; prd0[19] = 0; if (build) prd0[1:0] = ep1; end
    if (save && st == WAIT) begin prwe = 1; prd0[1:0] = ep1; prd0[5:2] = gen + 4'd1; prd0[18:10] = 0; prq = 0; end
  end
  always @(posedge clk) begin
    n1 <= n; v1 <= 0; ok <= 0; nok <= 1; iq <= 0; dq <= 0;
    if (st == RUN) begin iq <= ireq; dq <= dreq; end
    ibk <= ia[10:8]; ifq <= ifo; dwq <= dwe; dbq <= dbe; daq <= st == LOAD ? romrow : da; dfq <= dfo; dwr <= dw;
    if (spoil) told <= 1;
    if (store) S <= S ^ wx; if (asked && cnt[8]) full <= 1;
    case (st)
      RUN: begin if (seal) sealed <= 1; if (walk && !dq) begin st <= PASS; commit <= 1; n <= 0; end end
      UNDO: if (n[8]) begin if (!v1) begin st <= TEST; n <= 0; end end else begin n <= n - 9'd1; v1 <= 1; end
      TEST: begin n <= n + 9'd1; if (n[1:0] == 1) keep <= ps; again <= lost_; if (n == 31) begin n <= 0; sk <= 0; again <= 0; if (img) st <= LOAD; else if (swap) begin st <= WIPE; wm <= 8'd1 << sb; wiped <= 8'd1 << sb; end else st <= PASS; end end
      WIPE: begin n <= n + 9'd1; if (n == 255) begin st <= PASS; n <= 0; end end
      PASS: begin
        n <= n + 9'd1; v1 <= n < 264;
        if (v1) begin
          if (!none) taint <= 1;
          if (n1 >= 7) begin
            if (!line1[8]) sum <= sum1 ^ R;
            seen <= seen | er; if (!none) holes <= 1; if (!none && !mend) hard <= 1; for (i = 0; i < 8; i = i + 1) if (er[i] && !many[5*i+4]) many[5*i +: 5] <= many[5*i +: 5] + 5'd1;
            if (!commit && !build) begin if (|sp && !cp[4]) cp <= cp + 5'd1; if (|sq && !cq[4]) cq <= cq + 5'd1; if (ep_) badp <= 1; if (eq_) badq <= 1; if (open_ || (!eq_ && none && !taint && TQ != 0)) begin open <= 1; hard <= 1; end if (mend) fixnow <= fixnow | er; end
          end
        end else begin if (n == 0) begin cp <= 0; cq <= 0; holes <= 0; open <= 0; many <= 0; sum <= 0; taint <= 0; seen <= 0; hard <= 0; badp <= 0; badq <= 0; end end
        if (end_pass) begin
          n <= 0; sk <= 0; tries <= tries + 3'd1; if (!commit && !build) begin nop <= nop || cp[4]; noq <= noq || cq[4]; end
          if (commit) begin st <= WAIT; ok <= sum == S && !holes && !full; nok <= !(sum == S && !holes && !full); end
          else if (build) begin if (!holes && sum == S) st <= NEXT; else if (loaded) st <= LOAD; else build <= 0; end
          else if (clean) begin S <= sum; if (badp || badq || open) build <= 1; else st <= NEXT; end
          else if (tries == 5 || three) st <= LOAD;
          else if (swap) begin st <= WIPE; wm <= 8'd1 << sb | heavy; wiped <= wiped | heavy; again <= 0; end
          else if (|(heavy & ~wiped)) begin st <= WIPE; wm <= heavy & ~wiped; wiped <= wiped | heavy; end
          else if (hard) begin st <= DIAG; d <= 0; ph <= 0; end
          fixed <= swap ? 8'd0 : fixed | fixnow; fixnow <= 0;
        end end
      DIAG: begin ph <= !ph; if (ph) begin
          if (mend) begin st <= CHAIN; cr <= mrow; last <= mbank; fixed <= fixed | who; end
          else if (open_) begin st <= SEEK; sk <= 0; want <= T; end
          else if (d == 256) st <= PASS; else d <= d + 9'd1; end end
      // One line all around the torus: a word given back by its diagonal leaves its row with one hole less, and so on.
      CHAIN: begin ph <= !ph; if (ph) begin
          if (mend && mbank != last) begin st <= DIAG; fixed <= fixed | who; d <= cr + {6'd0, mbank} >= 257 ? cr + {6'd0, mbank} - 9'd257 : cr + {6'd0, mbank}; end
          else begin st <= DIAG; if (d == 256) begin st <= PASS; end else d <= d + 9'd1; end end end
      SEEK: begin ph <= !ph; if (ph) begin if (hit) begin fixed <= fixed | who; again <= again | (fixed & who); end if (hit || sk == 7) begin if (d == 256) st <= PASS; else begin st <= DIAG; d <= d + 9'd1; end end else sk <= sk + 3'd1; end end
      LOAD: begin v1 <= !n[8]; S <= v1 ? S ^ wx : 39'd0; if (n[8]) begin st <= PASS; build <= 1; loaded <= 1; n <= 0; end else if (n == 255 && sk != 7) begin n <= 0; sk <= sk + 3'd1; end else n <= n + 9'd1; end
      WAIT: begin ok <= ok; nok <= nok; if (save) begin st <= RUN; commit <= 0; sealed <= 0; end end
      NEXT: begin st <= RUN; build <= 0; sealed <= 0; end
      default: st <= UNDO;
    endcase
    if (clr) begin st <= UNDO; told <= 0; n <= cnt - 9'd1; v1 <= 0; build <= 0; commit <= 0; sealed <= 1; full <= 0; tries <= 0; loaded <= 0; nop <= 0; noq <= 0; again <= 0; wiped <= 0; fixed <= 0; fixnow <= 0; ph <= 0; iq <= 0; dq <= 0; ok <= 0; nok <= 1; end
  end
endmodule

// One for each processor: what leaves it is folded and checked, values for the arbiter wait two cycles, loads of the inputs are answered.
module sportello_uno(input wire clk, clr, go, who, ireq, dreq, dwe, minor, input wire [31:0] iaddr, daddr, wdata, input wire [3:0] be,
  input wire [38:0] cird, cdrd, input wire cival, cdval, cdwe, input wire [3:0] cbe, input wire cbusy, input wire [2:0] ack, input wire [38:0] inw,
  output reg irv, ierr, drv, derr, output wire [38:0] ird, drd, output wire mireq, mdreq, mwe, seal, output wire [3:0] mbe, output wire [10:0] mia, mda, output wire [6:0] mif, mdf, output wire [38:0] mdw,
  output wire [6:0] inidx, output wire v, output wire [2:0] kind, output wire [6:0] idx, output wire [38:0] data, output wire alert);
  parameter OUT = 4, HELD = 20, INS = 16, EACH = 1;  // values sent in the first stage: INS; in each of the others: EACH
  wire imem = iaddr[31:13] == 19'h00080, dmem = daddr[31:13] == 19'h00080;  // only the 8 KiB that exist
  assign mireq = ireq && imem, mdreq = dreq && dmem, mwe = dwe, mbe = be, mia = iaddr[12:2], mda = daddr[12:2];
  fold f1({4'd0, iaddr[12:2]}, mif); fold f2({4'd0, daddr[12:2]}, mdf); wire [6:0] cw; enc e1(wdata, cw); assign mdw = {cw, wdata};
  wire dev = daddr[31:12] == 20'h20000, page = daddr[31:10] == (who ? 22'h080005 : 22'h080004), num = daddr == 32'h20000018;
  assign inidx = daddr[8:2]; wire inok = page && !daddr[9] && daddr[8:2] < INS;
  reg mq, wq, pq, nq, iq; reg [3:0] bq; reg [6:0] fq; wire [6:0] fi; fold f3({8'd0, daddr[8:2]}, fi);
  wire [38:0] number = who ? {7'h2A ^ 7'h2A, 32'd2} : 39'd1; wire [6:0] cn; enc e2(number[31:0], cn);
  assign ird = cird, drd = pq ? inw ^ {fq, 32'd0} : nq ? {cn, number[31:0]} : cdrd;
  // Values on their way: one register, then a short queue.
  reg sealed; wire push = dreq && dwe && dev && !sealed; wire [31:0] a = daddr; 
  reg [2:0] k; reg [6:0] x;
  wire [9:0] i0 = a[11:2] - 10'h040, j0 = a[11:2] - 10'h200; wire [9:0] m = i0 < 256 ? i0 : j0; wire isp = i0 < 256, ism = !isp && j0 < 256;
  wire [9:0] num_ = m < 64 ? m : m - 10'd64 + OUT; wire good = m < 64 ? m < OUT : num_ < HELD;
  always @* begin k = 7; x = 0; if (a[11:0] == 12'h004) k = 4; if (&be) begin if (a[11:0] == 12'h010) k = 2; if (a[11:0] == 12'h014) k = 3; if (isp && good) begin k = 0; x = num_[6:0]; end if (ism && good) begin k = 1; x = num_[6:0]; end end end
  assign seal = push && (a[11:0] == 12'h010 || a[11:0] == 12'h014 || a[11:0] == 12'h004);
  wire [6:0] fk; fold f4({2'b01, 3'd0, k, x}, fk);
  reg p1; reg [48:0] d1; reg [2:0] q; reg [48:0] q0, q1, q2; wire take = (ack[0] & ack[1]) | (ack[2] & (ack[0] | ack[1])); reg over; reg [12:0] wait_;
  assign v = q[0], kind = q0[48:46], idx = q0[45:39], data = q0[38:0];
  wire wrong = (iq != cival) || (mq != cdval) || (mq && (wq != cdwe || bq != cbe));
  // A stage ends only if all its values have left: two paths that both lose the same ones would agree.
  reg [6:0] sent; reg lost; wire [31:0] told = who ? ~wdata : wdata; wire ends = push && (a[11:0] == 12'h010 || a[11:0] == 12'h014);
  assign alert = minor || (wrong && !sealed) || over || lost || (&wait_[12:11]);
  reg [2:0] t; reg [48:0] t0, t1, t2;
  always @* begin t = q; t0 = q0; t1 = q1; t2 = q2; if (take && q[0]) begin t = {1'b0, q[2:1]}; t0 = q1; t1 = q2; end
    if (p1) begin if (!t[0]) begin t0 = d1; t[0] = 1; end else if (!t[1]) begin t1 = d1; t[1] = 1; end else if (!t[2]) begin t2 = d1; t[2] = 1; end end end
  always @(posedge clk) begin
    irv <= ireq; ierr <= ireq && !imem; drv <= dreq; derr <= dreq && !(dmem || (dwe ? dev : inok || num));
    iq <= mireq; mq <= mdreq; wq <= dwe; bq <= be; pq <= dreq && !dwe && inok; nq <= dreq && !dwe && num; fq <= fi;
    p1 <= push; d1 <= {k, x, cw ^ fk, wdata}; q <= t; q0 <= t0; q1 <= t1; q2 <= t2; if (p1 && &q && !take) over <= 1; if (seal) sealed <= 1;
    if (push && k < 2) sent <= sent + 7'd1; if (ends && sent != (told == 32'd1 ? INS : EACH)) lost <= 1;
    wait_ <= cbusy ? wait_ + 13'd1 : 13'd0;
    if (clr) begin iq <= 0; irv <= 0; drv <= 0; ierr <= 0; derr <= 0; mq <= 0; pq <= 0; nq <= 0; p1 <= 0; q <= 0; over <= 0; sealed <= 0; sent <= 0; lost <= 0; end if (go) wait_ <= 0;
  end
endmodule

// The comparison is made apart: a tool that sees both counters would drop what is needless without faults.
module pari(input wire al0, al1, dreq, input wire irv, irv_c, input wire ierr, ierr_c, input wire drv, drv_c, input wire derr, derr_c, input wire [38:0] ird, ird_c, input wire [38:0] drd, drd_c, input wire mireq, mireq_c, input wire mdreq, mdreq_c, input wire mwe, mwe_c, input wire seal, seal_c, input wire [3:0] mbe, mbe_c, input wire [10:0] mia, mia_c, input wire [10:0] mda, mda_c, input wire [6:0] mif, mif_c, input wire [6:0] mdf, mdf_c, input wire [38:0] mdw, mdw_c, input wire [6:0] inidx, inidx_c, input wire v, v_c, input wire [2:0] kind, kind_c, input wire [6:0] idx, idx_c, input wire [38:0] data, data_c, output wire alert);
  assign alert = al0 || al1 || irv != irv_c || ierr != ierr_c || drv != drv_c || derr != derr_c
    || (irv && ird != ird_c)
    || (drv && drd != drd_c) || mireq != mireq_c || mdreq != mdreq_c
    || (mdreq && mwe != mwe_c) || seal != seal_c
    || (mdreq && mbe != mbe_c)
    || (mireq && mia != mia_c)
    || (mdreq && mda != mda_c)
    || (mireq && mif != mif_c)
    || (mdreq && mdf != mdf_c)
    || (mdreq && mdw != mdw_c)
    || (dreq && inidx != inidx_c) || v != v_c
    || (v && kind != kind_c)
    || (v && idx != idx_c)
    || (v && data != data_c);
endmodule

// Two equal counters with wires of their own, compared at every cycle: if they differ the arbiter hears an alert, so a broken counter has a name.
module sportello(input wire clk,
  input wire clr, clr_b, input wire go, go_b, input wire who, who_b, input wire ireq, ireq_b, input wire dreq, dreq_b, input wire dwe, dwe_b, input wire minor, minor_b, input wire [31:0] iaddr, iaddr_b, input wire [31:0] daddr, daddr_b, input wire [31:0] wdata, wdata_b, input wire [3:0] be, be_b, input wire [38:0] cird, cird_b, input wire [38:0] cdrd, cdrd_b, input wire cival, cival_b, input wire cdval, cdval_b, input wire cdwe, cdwe_b, input wire [3:0] cbe, cbe_b, input wire cbusy, cbusy_b, input wire [2:0] ack, ack_b, input wire [38:0] inw, inw_b,
  output wire irv, output wire ierr, output wire drv, output wire derr, output wire [38:0] ird, output wire [38:0] drd, output wire mireq, output wire mdreq, output wire mwe, output wire seal, output wire [3:0] mbe, output wire [10:0] mia, output wire [10:0] mda, output wire [6:0] mif, output wire [6:0] mdf, output wire [38:0] mdw, output wire [6:0] inidx, output wire v, output wire [2:0] kind, output wire [6:0] idx, output wire [38:0] data, output wire alert);
  parameter OUT = 4, HELD = 20, INS = 16, EACH = 1; wire al0, al1;
  wire irv_c; wire ierr_c; wire drv_c; wire derr_c; wire [38:0] ird_c; wire [38:0] drd_c; wire mireq_c; wire mdreq_c; wire mwe_c; wire seal_c; wire [3:0] mbe_c; wire [10:0] mia_c; wire [10:0] mda_c; wire [6:0] mif_c; wire [6:0] mdf_c; wire [38:0] mdw_c; wire [6:0] inidx_c; wire v_c; wire [2:0] kind_c; wire [6:0] idx_c; wire [38:0] data_c;
  (* keep_hierarchy *) sportello_uno #(.OUT(OUT), .HELD(HELD), .INS(INS), .EACH(EACH)) prima(.clk(clk), .clr(clr), .go(go), .who(who), .ireq(ireq), .dreq(dreq), .dwe(dwe), .minor(minor), .iaddr(iaddr), .daddr(daddr), .wdata(wdata), .be(be), .cird(cird), .cdrd(cdrd), .cival(cival), .cdval(cdval), .cdwe(cdwe), .cbe(cbe), .cbusy(cbusy), .ack(ack), .inw(inw), .irv(irv), .ierr(ierr), .drv(drv), .derr(derr), .ird(ird), .drd(drd), .mireq(mireq), .mdreq(mdreq), .mwe(mwe), .seal(seal), .mbe(mbe), .mia(mia), .mda(mda), .mif(mif), .mdf(mdf), .mdw(mdw), .inidx(inidx), .v(v), .kind(kind), .idx(idx), .data(data), .alert(al0));
  (* keep_hierarchy *) sportello_uno #(.OUT(OUT), .HELD(HELD), .INS(INS), .EACH(EACH)) seconda(.clk(clk), .clr(clr_b), .go(go_b), .who(who_b), .ireq(ireq_b), .dreq(dreq_b), .dwe(dwe_b), .minor(minor_b), .iaddr(iaddr_b), .daddr(daddr_b), .wdata(wdata_b), .be(be_b), .cird(cird_b), .cdrd(cdrd_b), .cival(cival_b), .cdval(cdval_b), .cdwe(cdwe_b), .cbe(cbe_b), .cbusy(cbusy_b), .ack(ack_b), .inw(inw_b), .irv(irv_c), .ierr(ierr_c), .drv(drv_c), .derr(derr_c), .ird(ird_c), .drd(drd_c), .mireq(mireq_c), .mdreq(mdreq_c), .mwe(mwe_c), .seal(seal_c), .mbe(mbe_c), .mia(mia_c), .mda(mda_c), .mif(mif_c), .mdf(mdf_c), .mdw(mdw_c), .inidx(inidx_c), .v(v_c), .kind(kind_c), .idx(idx_c), .data(data_c), .alert(al1));
  (* keep_hierarchy *) pari confronto(.al0(al0), .al1(al1), .dreq(dreq), .irv(irv), .irv_c(irv_c), .ierr(ierr), .ierr_c(ierr_c), .drv(drv), .drv_c(drv_c), .derr(derr), .derr_c(derr_c), .ird(ird), .ird_c(ird_c), .drd(drd), .drd_c(drd_c), .mireq(mireq), .mireq_c(mireq_c), .mdreq(mdreq), .mdreq_c(mdreq_c), .mwe(mwe), .mwe_c(mwe_c), .seal(seal), .seal_c(seal_c), .mbe(mbe), .mbe_c(mbe_c), .mia(mia), .mia_c(mia_c), .mda(mda), .mda_c(mda_c), .mif(mif), .mif_c(mif_c), .mdf(mdf), .mdf_c(mdf_c), .mdw(mdw), .mdw_c(mdw_c), .inidx(inidx), .inidx_c(inidx_c), .v(v), .v_c(v_c), .kind(kind), .kind_c(kind_c), .idx(idx), .idx_c(idx_c), .data(data), .data_c(data_c), .alert(alert));
endmodule

// One for each copy of the arbiter: two queues, one value at a time, the first path first.
module canale(input wire v0, v1, al0, al1, ok0, nok0, ok1, nok1, input wire [2:0] k0, k1, input wire [6:0] i0, i1, input wire [38:0] d0, d1,
  output wire valid, alert, alert2, walk, walk2, output wire [2:0] kind, output wire [6:0] idx, output wire [38:0] data, output wire [1:0] ack);
  wire quiet = !(al0 || al1), a = quiet && v0, b = quiet && v1 && !v0;
  assign ack = {b, a}, valid = a || b, alert = al0, alert2 = al1, walk = ok0 && !nok0, walk2 = ok1 && !nok1;
  assign kind = ({3{a}} & k0) | ({3{b}} & k1), idx = ({7{a}} & i0) | ({7{b}} & i1), data = ({39{a}} & d0) | ({39{b}} & d1);
endmodule

// One for each path: the values wait here with the number of their stage; they count when the arbiter has passed that stage. Nothing moves.
// A cell of a stage already passed is not written again; an order to go back sweeps away what has not been passed.
module deposito(input wire clk, me, clr, valid, input wire [2:0] kind, input wire [6:0] idx, input wire [38:0] data, input wire [2:0] st0, st1, st2, input wire [42:0] q,
  output wire en, we, output wire [5:0] row, wrow, output wire [42:0] wd);
  parameter OUT = 4; reg on, sweep, swept; reg [5:0] i, c; reg [38:0] d; wire [2:0] stage = (st0 & st1) | (st2 & (st0 | st1));
  wire take = valid && kind == {2'd0, me} && idx < OUT; assign en = take || sweep, row = sweep ? c : idx[5:0];
  wire [6:0] e, f, g, h, k; fold z({2'b01, 3'd0, 2'd0, me, 1'b0, i}, e); synd t(d ^ {e, 32'd0}, k);  // the kind and the number that came with the value
  fold a({4'd0, me, 1'b1, q[41:39], i}, f); fold b({4'd0, me, 1'b1, stage, i}, g); synd s(q[38:0] ^ {f, 32'd0}, h);
  wire given = q[42] && h == 0 && q[41:39] < stage; assign we = !given && (swept || (on && k == 0)), wrow = i, wd = swept ? 43'd0 : {1'b1, stage, d ^ {e ^ g, 32'd0}};
  always @(posedge clk) begin on <= take && !sweep; swept <= sweep; i <= row; d <= data; c <= c + 6'd1; if (c == OUT - 1) sweep <= 0; if (clr) begin sweep <= 1; c <= 0; on <= 0; end end
endmodule
