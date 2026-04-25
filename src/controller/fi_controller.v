module fi_top #(parameter DW=32,NIP=64)(
  input clk,rst_n,output [NIP-1:0] fi_inject,fi_mask,
  input [DW-1:0] golden,tmr_a,tmr_b,output [3:0] leds);
  wire [DW-1:0] dout; wire done,err,dalert; wire [31:0] dcnt; wire drdy;
  reg [DW-1:0] ca={DW{1'b0}},cd={DW{1'b0}}; reg ct=0;
  always @(posedge clk) if(!rst_n) begin ca={DW{1'b0}};cd={DW{1'b0}};ct<=0;end else ct<=0;
  fi_injector #(.DW(DW),.NIP(NIP)) u_i(.clk(clk),.rst_n(rst_n),.fi_trigger(ct),.fi_address(ca),.fi_data_in(cd),.fi_data_out(dout),.fi_done(done),.fi_error(err),.fi_inject(fi_inject),.fi_mask(fi_mask),.fi_fault_count(),.fi_detection_count());
  fi_detector #(.DW(DW),.NCP(NIP)) u_d(.clk(clk),.rst_n(rst_n),.golden(golden),.tmr_a(tmr_a),.tmr_b(tmr_b),.fi_active(fi_inject),.alert(dalert),.mismatch(),.det_count(dcnt),.en(1'b1),.drdy(drdy));
  assign leds={err,dalert,done,ct};
endmodule
