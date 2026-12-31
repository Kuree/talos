// RUN: talos -O0 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A source can change and change back before the evaluator runs (4.9.2).
module top;
  int k, d, x, reads, tests;
  function automatic int read_d(int v);
    reads++;
    return v;
  endfunction
  function automatic int read_x(int v);
    tests++;
    return v;
  endfunction

  initial begin
    assign d = read_d(k);
    force x = read_x(k);
    k = 1;
    k = 0;
    #1 $display("pulse %0d %0d %0d %0d", d, reads, x, tests);
    k = 2;
    #1 $display("change %0d %0d %0d %0d", d, reads, x, tests);
    // CHECK: pulse 0 2 0 2
    // CHECK-NEXT: change 2 3 2 3
  end
endmodule
