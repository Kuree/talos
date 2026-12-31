// RUN: talos %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A continuous assignment that calls a function does not wait for a static
// variable that the function itself changes, but it does wait for one that it
// names directly (IEEE 1800-2023 10.3.2).
module top;
  int a = 1, calls_seen, direct;
  int runs;

  function int sum(int n);
    static int i;
    static int total;
    total = 0;
    for (i = 0; i < n; i++)
      total += i;
    return total;
  endfunction

  function int next(int n);
    static int count;
    count = count + n;
    return count;
  endfunction

  assign calls_seen = sum(a);
  assign direct = next.count + 100;
  always @(calls_seen) runs++;

  initial begin
    #1 $display("%0d %0d", calls_seen, direct);
    a = 4;
    #1 $display("%0d %0d", calls_seen, direct);
    void'(next(5));
    #1 $display("%0d %0d", calls_seen, direct);
    // CHECK: 0 100
    // CHECK-NEXT: 6 100
    // CHECK-NEXT: 6 105
    // CHECK-NEXT: runs 1
    $display("runs %0d", runs);
    $finish;
  end
endmodule
