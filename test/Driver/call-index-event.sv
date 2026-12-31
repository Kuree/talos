// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The event expression evaluates the call upon entry and on each change
// of a. The first change leaves the result unchanged (9.4.2).
module top;
  function automatic int ix(int n);
    $write("E%0d ", $time);
    return n;
  endfunction
  function int held(int n);
    if (n) held = n;
  endfunction
  bit [3:0] a, b;
  initial begin
    @(posedge a[ix(1)]) $display("hit");
    @(posedge b[held(0)]) $display("held %0d", $time);
  end
  initial begin
    #1 a = 1;
    #1 a = 3;
    #1 void'(held(1));
    #1 b = 2;
    #1 b = 1;
  end
  // CHECK: {{^}}E0 E1 E2 hit
  // CHECK-NEXT: held 4
endmodule
