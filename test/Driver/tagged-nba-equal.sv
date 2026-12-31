// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A tagged NBA compares the tag and contents at commit. Whole queue
// assignments still outdate the old element references (7.10.3, 10.4.2).
module top;
  typedef union tagged { int q[$]; logic [143:0] bits; } U;
  int row[$] = {1};
  U x;
  int hits;
  task automatic edit(ref int n);
    #2 n = 7;
  endtask
  task automatic watch(ref int n);
    @(n) $display("old %0d at %0d", n, $time);
  endtask
  always @* if ($time && x.q.size()) hits++;
  initial begin
    x = tagged q row;
    #1 fork edit(x.q[0]); watch(x.q[0]); join_none
    #1 x <= x;
    #2 x.q <= x.q;
    #1 $display("same %0d hits %0d", x.q[0], hits);
    x <= #2 x;
    #1 x.q[0] = 2;
    #2 $display("restored %0d hits %0d", x.q[0], hits);
  end
  // CHECK: old 7 at 3
  // CHECK-NEXT: same 1 hits 0
  // CHECK-NEXT: restored 1 hits 2
endmodule
