// Test harness: the unmodified Ibex top level with its lockstep shadow core.
// The memory is modelled in driver.cpp: every request is granted at once and
// answered in the next cycle. Only registers under u_dut receive faults.
module ibex_harness (
  input  logic        clk_i,
  input  logic        rst_ni,
  input  logic        instr_rvalid_i,
  input  logic        instr_err_i,
  input  logic [31:0] instr_rdata_i,
  input  logic        data_rvalid_i,
  input  logic        data_err_i,
  input  logic [31:0] data_rdata_i,
  output logic        instr_req_o,
  output logic [31:0] instr_addr_o,
  output logic        data_req_o,
  output logic        data_we_o,
  output logic [3:0]  data_be_o,
  output logic [31:0] data_addr_o,
  output logic [31:0] data_wdata_o,
  output logic        alert_minor_o,
  output logic        alert_internal_o,
  output logic        alert_bus_o
);
  // The memory returns correct integrity bits.
  logic [38:0] instr_enc, data_enc;
  prim_secded_inv_39_32_enc u_instr_enc (.data_i(instr_rdata_i), .data_o(instr_enc));
  prim_secded_inv_39_32_enc u_data_enc (.data_i(data_rdata_i), .data_o(data_enc));

  // As in OpenTitan's Earl Grey chip, but without instruction cache, memory
  // protection, bit manipulation, debug triggers and performance counters.
  ibex_top #(
    .SecureIbex     (1'b1),
    .LockstepOffset (1),
    .RV32M          (ibex_pkg::RV32MSingleCycle),
    .RV32B          (ibex_pkg::RV32BNone),
    .RegFile        (ibex_pkg::RegFileFF),
    .BranchTargetALU(1'b1),
    .WritebackStage (1'b1)
  ) u_dut (
    .clk_i, .rst_ni,
    .test_en_i(1'b0), .scan_rst_ni(1'b1),
    .ram_cfg_icache_tag_i('0), .ram_cfg_icache_tag_o(),
    .ram_cfg_icache_data_i('0), .ram_cfg_icache_data_o(),
    .cheriot_enable_i(ibex_pkg::IbexMuBiOff),
    .cheriot_enable_shadow_i(ibex_pkg::IbexMuBiOff),
    .cheriot_enable_cmp_i(ibex_pkg::IbexMuBiOff),
    .hart_id_i(32'h0), .boot_addr_i(32'h0010_0000), .trvk_heap_base_addr_i(32'h0),
    .instr_req_o, .instr_gnt_i(1'b1), .instr_rvalid_i, .instr_addr_o,
    .instr_rdata_i(instr_enc[31:0]), .instr_rdata_intg_i(instr_enc[38:32]), .instr_err_i,
    .data_req_o, .data_gnt_i(1'b1), .data_rvalid_i, .data_we_o, .data_be_o, .data_addr_o, .data_wdata_o,
    .data_wdata_intg_o(), .data_tag_o(),
    .data_rdata_i(data_enc[31:0]), .data_rdata_intg_i(data_enc[38:32]),
    .data_tag_i(ibex_pkg::IbexMuBiOff), .data_err_i,
    .trvk_revbm_req_o(), .trvk_revbm_gnt_i(1'b0), .trvk_revbm_rvalid_i(1'b0), .trvk_revbm_addr_o(),
    .trvk_revbm_rdata_i(32'h0), .trvk_revbm_rdata_intg_i(7'h0), .trvk_revbm_err_i(1'b0),
    .irq_software_i(1'b0), .irq_timer_i(1'b0), .irq_external_i(1'b0), .irq_fast_i(15'h0), .irq_nm_i(1'b0),
    .scramble_key_valid_i(1'b0), .scramble_key_i('0), .scramble_nonce_i('0), .scramble_req_o(),
    .debug_req_i(1'b0), .crash_dump_o(), .double_fault_seen_o(),
    .fetch_enable_i(ibex_pkg::IbexMuBiOn), .mcounteren_writable_i(ibex_pkg::IbexMuBiOff),
    .alert_minor_o, .alert_major_internal_o(alert_internal_o), .alert_major_bus_o(alert_bus_o),
    .core_sleep_o(), .lockstep_cmp_en_o(),
    .data_req_shadow_o(), .data_we_shadow_o(), .data_be_shadow_o(), .data_addr_shadow_o(),
    .data_wdata_shadow_o(), .data_wdata_intg_shadow_o(),
    .instr_req_shadow_o(), .instr_addr_shadow_o(),
    .trvk_revbm_req_shadow_o(), .trvk_revbm_addr_shadow_o()
  );
endmodule

// The clock is never stopped: the programs do not sleep.
module prim_clock_gating #(
  parameter bit NoFpgaGate    = 1'b0,
  parameter bit FpgaBufGlobal = 1'b1
) (
  input        clk_i,
  input        en_i,
  input        test_en_i,
  output logic clk_o
);
  logic unused;
  assign unused = en_i ^ test_en_i;
  assign clk_o  = clk_i;
endmodule
