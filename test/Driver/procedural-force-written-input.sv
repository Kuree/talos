// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The function changes its own input through ref. At suspension the
// variable holds a new queue, even in the first evaluation (10.6.2).
module top;
  int q[$] = '{1}, d;
  function automatic int bump(ref int t[$]);
    int x = t[0] + 1;
    t = '{x};
    return x;
  endfunction
  function automatic int read();
    return bump(q);
  endfunction
  initial begin
    force d = read();
    #1 $display("%0d", d);
    q[0] = 5;
    #1 $display("%0d", d);
    q[0] = 9;
    #1 $display("%0d", d);
    // CHECK: 2
    // CHECK-NEXT: 6
    // CHECK-NEXT: 10
  end
endmodule
