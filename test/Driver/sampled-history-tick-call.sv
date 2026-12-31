// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A history evaluated at every tick uses the same inputs as a history
// reached only on some ticks (16.9.3). A current call reads live d.
module top;
  bit c;
  int d = 3;
  function automatic int f(int i); return d + i; endfunction
  always @(posedge c)
    $display("%0d %0d", $sampled(f(0)), $past(f(0)));
  initial begin
    #1 d = 8; #0 c = 1;
    #1 c = 0;
    #1 d = 9; #0 c = 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule

// CHECK: 8 3
// CHECK-NEXT: 9 3
// CHECK-NEXT: 9 8
