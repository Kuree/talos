// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A function reached through another function reads the same net as a
// direct selection. Before the first tick its integer value is X (16.5.1).
module top;
  bit clk;
  integer d[2];
  wire integer w[2] = d;
  function automatic int read_net(); return int'(w[1]); endfunction
  function automatic int f(int j); return read_net() + j; endfunction
  always @(posedge clk)
    for (int i = 0; i < 1; ++i)
      $display("%0d %0d %b%b%b%b", $past(f(i)), $past(int'(w[1])),
               $rose(f(i)), $fell(f(i)), $stable(f(i)), $changed(f(i)));
  initial for (int n = 3; n < 7; ++n) begin
    d[1] = n;
    #1 clk = 1;
    #1 clk = 0;
  end
endmodule

// CHECK: 0 0 1001
// CHECK-NEXT: 3 3 0101
// CHECK-NEXT: 4 4 1001
// CHECK-NEXT: 5 5 0101
