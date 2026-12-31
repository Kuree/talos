// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Two past values on the same clock go back two ticks. This also holds
// for the global clock and for an edge of a net bit (16.9.3, 16.9.4).
module top;
  bit clk;
  wire [1:0] w = {1'b0,clk};
  global clocking gb @(posedge clk); endclocking
  int n;
  always @(posedge clk)
    for (int i = 0; i < 1; ++i)
      $display("%0d %0d", $past_gclk($past_gclk(n+i)),
               $past($past(n+i,1,,@(posedge w[0])),1,,@(posedge top.w[0])));
  initial repeat (5) begin
    #1 clk = 1;
    #1 clk = 0;
    n++;
  end
endmodule

// CHECK-COUNT-3: 0 0
// CHECK-NEXT: 1 1
// CHECK-NEXT: 2 2
