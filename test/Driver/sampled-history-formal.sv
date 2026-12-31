// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A function's automatic input has its current value, even on a tick
// where there is no previous value of n (16.5.1).
module top;
  bit c;
  int n;
  function automatic int f(int off);
    return $past(n + off, 1, , @(posedge c));
  endfunction
  always @(posedge c) $display("%0d %0d", f(n), f(n+2));
  initial repeat (3) begin
    #1 c = 1;
    #1 c = 0;
    n++;
  end
endmodule

// CHECK: 0 2
// CHECK-NEXT: 1 3
// CHECK-NEXT: 3 5
