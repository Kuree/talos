// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The guard is sampled at the edge. A later state change uses the time
// of the clock edge (30.4.3, 30.4.4.3, 30.6).
module cell_t(input wire clk, d, en, output wire y);
  logic state=0;
  always @(posedge clk) #2 state <= d;
  assign y = state;
  specify if (en) (posedge clk => (y +: d)) = 5; endspecify
endmodule
module top;
  bit clk, d=1, en=1;
  wire y;
  cell_t dut(clk,d,en,y);
  initial begin
    #10 clk=1;
    #1 en=0;
    #9 clk=0; d=0;
    #10 clk=1;
    #1 en=1;
  end
  always @(y) if ($time>5) $display("%0d %b",$time,y);
endmodule
// CHECK: 15 1
// CHECK-NEXT: 32 0
