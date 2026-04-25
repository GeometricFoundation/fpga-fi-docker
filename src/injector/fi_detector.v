module fi_detector #(parameter DW=32,NCP=64)(
  input clk,rst_n,
  input [DW-1:0] golden,tmr_a,tmr_b,
  input [NCP-1:0] fi_active,
  output alert,output [DW-1:0] mismatch,output [31:0] det_count,input en);
  wire [DW-1:0] ma=golden^tmr_a,mb=golden^tmr_b; wire any=|(ma|mb);
  reg [DW-1:0] mm={DW{1'b0}}; reg al=0; reg [31:0] dc=0;
  always @(posedge clk or negedge rst_n) if(!rst_n) begin mm={DW{1'b0}};al=0;dc=0;end
  else if(en&&any&&|fi_active) begin mm<=ma|mb;al<=1;dc<=dc+1;end else begin mm<={DW{1'b0}};al<=0;end
  assign alert=al; assign mismatch=mm; assign det_count=dc;
endmodule
