module fi_injector #(parameter DW=32,NIP=64)(
  input clk,rst_n,fi_trigger,
  input [DW-1:0] fi_address,fi_data_in,
  output [DW-1:0] fi_data_out,
  output fi_done,fi_error,
  output [NIP-1:0] fi_inject,fi_mask,
  output [31:0] fi_fault_count,fi_detection_count);
  reg [NIP-1:0] inj={NIP{1'b0}},mask={NIP{1'b1}};
  reg [31:0] fc=0,dc=0; reg [1:0] st=0;
  always @(posedge clk or negedge rst_n) if(!rst_n) begin inj={NIP{1'b0}};mask={NIP{1'b1}};fc=0;dc=0;st=0; end else case(st)
    0: if(fi_trigger) begin st<=1; inj[fi_address[5:0]]<=~inj[fi_address[5:0]]; fc<=fc+1; end
    1: st<=2; 2: begin if(fi_data_out!=fi_data_in) dc<=dc+1; st<=3; end
    3: begin inj[fi_address[5:0]]<=0; st<=0; end endcase
  assign fi_inject=inj; assign fi_mask=mask; assign fi_fault_count=fc; assign fi_detection_count=dc;
  assign fi_done=(st==3); assign fi_error=0; assign fi_data_out=fi_data_in;
endmodule
