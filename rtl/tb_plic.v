// Runs every fault of faults.txt ("cycle bit span") next to a fault-free copy
// and writes one outcome code per line, in the order of fi_sim OUTCOMES.
`timescale 1ns/1ps
module tb_plic;
  parameter PROT = 0;
  parameter NC = 256;
  localparam W = PROT == 1 ? 63 : PROT == 2 ? 153 : PROT == 3 ? 102 : 51;
  reg clk, rst;
  reg [26:0] stim [0:NC-1];
  reg [26:0] v;
  reg [W-1:0] flip;
  wire irq, irq_g, alarm, alarm_g;
  wire [3:0] id, id_g;
  wire [W-1:0] state, state_g;
  integer fi, fo, r, c, k, fc, fb, fn;
  reg mis, al;

  plic_ft #(.PROT(PROT)) dut(.clk(clk), .rst(rst), .req(v[7:0]), .claim(v[8]), .comp_v(v[9]),
    .comp_id(v[13:10]), .cfg_we(v[14]), .cfg_addr(v[18:15]), .cfg_data(v[26:19]),
    .flip(flip), .irq(irq), .id(id), .alarm(alarm), .state(state));
  plic_ft #(.PROT(PROT)) gold(.clk(clk), .rst(rst), .req(v[7:0]), .claim(v[8]), .comp_v(v[9]),
    .comp_id(v[13:10]), .cfg_we(v[14]), .cfg_addr(v[18:15]), .cfg_data(v[26:19]),
    .flip({W{1'b0}}), .irq(irq_g), .id(id_g), .alarm(alarm_g), .state(state_g));

  initial begin
    $readmemh("stim.hex", stim);
    fi = $fopen("faults.txt", "r");
    fo = $fopen("out.txt", "w");
    clk = 0;
    r = $fscanf(fi, "%d %d %d\n", fc, fb, fn);
    while (r == 3) begin
      v = 0; flip = 0; rst = 1; mis = 0; al = 0;
      #1 clk = 1; #1 clk = 0; #1 rst = 0;
      for (c = 0; c < NC; c = c + 1) begin
        v = stim[c];
        flip = 0;
        if (c == fc) for (k = 0; k < fn; k = k + 1) flip[fb + k] = 1'b1;
        #1;
        if (!mis && alarm) al = 1;
        if ({irq, id} !== {irq_g, id_g}) mis = 1;
        clk = 1; #1 clk = 0; #1;
      end
      $fwrite(fo, "%0d\n", mis ? (al ? 3 : 4) : al ? 2 : (state !== state_g) ? 1 : 0);
      r = $fscanf(fi, "%d %d %d\n", fc, fb, fn);
    end
    $fclose(fo);
    $finish;
  end
endmodule
