// PLIC-style interrupt controller, 8 sources, 1 target, with a fault
// injection port. Each set bit of `flip` inverts one storage bit at the
// next clock edge. Behaviour matches fi_sim/model.py.

module plic_comb(
  input  [50:0] s,
  input  [7:0]  req,
  input         claim, comp_v,
  input  [3:0]  comp_id,
  input         cfg_we,
  input  [3:0]  cfg_addr,
  input  [7:0]  cfg_data,
  output reg [50:0] n,
  output reg        irq,
  output reg [3:0]  id);
  wire [7:0] en   = s[31:24];
  wire [2:0] thr  = s[34:32];
  wire [7:0] pend = s[42:35];
  wire [7:0] ins  = s[50:43];
  reg [7:0] claim_oh, comp_oh;
  reg [3:0] best;
  reg [2:0] best_prio;
  integer i;
  always @* begin
    best = 4'd0;
    best_prio = 3'd0;
    for (i = 0; i < 8; i = i + 1)
      if (pend[i] && en[i] && s[3*i +: 3] > best_prio) begin
        best = i + 1;
        best_prio = s[3*i +: 3];
      end
    irq = best_prio > thr;
    id  = claim ? best : 4'd0;
    claim_oh = 8'd0;
    comp_oh  = 8'd0;
    for (i = 0; i < 8; i = i + 1) begin
      claim_oh[i] = claim && best == i + 1;
      comp_oh[i]  = comp_v && comp_id == i + 1 && en[i];
    end
    n = s;
    n[42:35] = (pend & ~claim_oh) | (req & ~ins & ~claim_oh);
    n[50:43] = (ins | claim_oh) & ~comp_oh;
    if (cfg_we) begin
      for (i = 0; i < 8; i = i + 1)
        if (cfg_addr == i + 1) n[3*i +: 3] = cfg_data[2:0];
      if (cfg_addr == 4'd9)  n[31:24] = cfg_data;
      if (cfg_addr == 4'd10) n[34:32] = cfg_data[2:0];
    end
  end
endmodule

module plic_parity(input [50:0] s, output [11:0] p);
  genvar g;
  generate for (g = 0; g < 8; g = g + 1) begin : prio
    assign p[g] = ^s[3*g +: 3];
  end endgenerate
  assign p[8]  = ^s[31:24];
  assign p[9]  = ^s[34:32];
  assign p[10] = ^s[42:35];
  assign p[11] = ^s[50:43];
endmodule

// PROT: 0 none, 1 parity per register, 2 triplicated registers with voter,
//       3 dual lockstep with output comparison
module plic_ft #(parameter PROT = 0,
                 parameter W = PROT == 1 ? 63 : PROT == 2 ? 153 : PROT == 3 ? 102 : 51)(
  input         clk, rst,
  input  [7:0]  req,
  input         claim, comp_v,
  input  [3:0]  comp_id,
  input         cfg_we,
  input  [3:0]  cfg_addr,
  input  [7:0]  cfg_data,
  input  [W-1:0] flip,
  output        irq,
  output [3:0]  id,
  output        alarm,
  output [W-1:0] state);
  reg  [W-1:0] st;
  wire [W-1:0] nx;
  assign state = st;
  always @(posedge clk) if (rst) st <= {W{1'b0}}; else st <= nx ^ flip;

  wire [50:0] cur, n;
  plic_comb u_a(.s(cur), .req(req), .claim(claim), .comp_v(comp_v), .comp_id(comp_id),
    .cfg_we(cfg_we), .cfg_addr(cfg_addr), .cfg_data(cfg_data), .n(n), .irq(irq), .id(id));

  generate
    if (PROT == 1) begin : g_parity
      wire [11:0] p_now, p_next;
      plic_parity u_now(.s(cur), .p(p_now));
      plic_parity u_next(.s(n), .p(p_next));
      assign cur = st[50:0];
      assign nx = {p_next, n};
      assign alarm = p_now != st[62:51];
    end else if (PROT == 2) begin : g_tmr
      wire [50:0] a = st[50:0], b = st[101:51], c = st[152:102];
      assign cur = (a & b) | (a & c) | (b & c);
      assign nx = {n, n, n};
      assign alarm = (a != b) || (a != c);
    end else if (PROT == 3) begin : g_lockstep
      wire [50:0] nb;
      wire irq_b;
      wire [3:0] id_b;
      plic_comb u_b(.s(st[101:51]), .req(req), .claim(claim), .comp_v(comp_v), .comp_id(comp_id),
        .cfg_we(cfg_we), .cfg_addr(cfg_addr), .cfg_data(cfg_data), .n(nb), .irq(irq_b), .id(id_b));
      assign cur = st[50:0];
      assign nx = {nb, n};
      assign alarm = {irq, id} != {irq_b, id_b};
    end else begin : g_none
      assign cur = st;
      assign nx = n;
      assign alarm = 1'b0;
    end
  endgenerate
endmodule
