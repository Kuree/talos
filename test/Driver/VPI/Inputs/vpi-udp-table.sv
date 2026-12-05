primitive comb_udp(output y, input a);
  table
    0 : 0;
    1 : 1;
  endtable
endprimitive

primitive seq_udp(output reg q, input clk, input d, input a, input b);
  initial q = 1'b0;
  table
    (01) 1 ? ? : ? : 1;
    (x?) ? ? ? : ? : -;
  endtable
endprimitive

primitive unused_udp(output y, input a);
  table
    0 : 1;
    1 : 0;
  endtable
endprimitive

module top;
  wire [3:2] copies;
  wire q;
  logic clk = 0;
  comb_udp copies_i[3:2](copies, 1'b1);
  seq_udp seq(q, clk, 1'b1, 1'b0, 1'b0);
  assign (supply0, supply1) q = 1'b0;
  import "DPI-C" context function void inspect_udp(bit after_edge);
  initial begin
    #1 inspect_udp(0);
    clk = 1;
    #1 inspect_udp(1);
  end
endmodule
