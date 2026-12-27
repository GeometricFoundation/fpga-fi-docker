// Test harness: the unmodified OpenTitan RV_PLIC behind OpenTitan's own bus
// host adapter, which generates and checks the TL-UL integrity codes.
// Only registers under u_dut receive faults.
module ot_harness (
  input  logic         clk_i,
  input  logic         rst_ni,
  input  logic         req_i,
  input  logic         we_i,
  input  logic [31:0]  addr_i,
  input  logic [31:0]  wdata_i,
  input  logic [221:0] intr_i,
  output logic         gnt_o,
  output logic         rvalid_o,
  output logic [31:0]  rdata_o,
  output logic         err_o,
  output logic         intg_err_o,
  output logic         irq_o,
  output logic [7:0]   irq_id_o,
  output logic         msip_o,
  output logic         alert_p_o,
  output logic         alert_n_o
);
  tlul_pkg::tl_h2d_t h2d;
  tlul_pkg::tl_d2h_t d2h;
  prim_alert_pkg::alert_rx_t [0:0] alert_rx;
  prim_alert_pkg::alert_tx_t [0:0] alert_tx;
  logic [7:0] irq_id [1];

  // No alert receiver: idle ping and no acknowledge, so an alert stays raised.
  assign alert_rx[0] = prim_alert_pkg::ALERT_RX_DEFAULT;
  assign alert_p_o   = alert_tx[0].alert_p;
  assign alert_n_o   = alert_tx[0].alert_n;
  assign irq_id_o    = irq_id[0];

  tlul_adapter_host #(
    .MAX_REQS(1),
    .EnableDataIntgGen(1),
    .EnableRspDataIntgCheck(1)
  ) u_host (
    .clk_i, .rst_ni,
    .req_i, .gnt_o, .addr_i, .we_i, .wdata_i,
    .wdata_intg_i('0),
    .be_i(4'hf),
    .instr_type_i(prim_mubi_pkg::MuBi4False),
    .user_rsvd_i('0),
    .valid_o(rvalid_o), .rdata_o, .rdata_intg_o(), .err_o, .intg_err_o,
    .tl_o(h2d), .tl_i(d2h)
  );

  rv_plic u_dut (
    .clk_i, .rst_ni,
    .tl_i(h2d), .tl_o(d2h),
    .intr_src_i(intr_i),
    .alert_rx_i(alert_rx), .alert_tx_o(alert_tx),
    .irq_o(irq_o), .irq_id_o(irq_id), .msip_o(msip_o)
  );
endmodule
