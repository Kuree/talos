// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Equal copy-out outdates element references without changing the live
// array (4.9.7, 7.6). A later write through the old reference stays private.
module top;
  int q[$] = {1, 2}, d[] = '{1, 2};
  int hits;
  task automatic give(output int a[2]);
    a = '{1, 2};
  endtask
  task automatic edit(ref int n);
    #2 n = 7;
    $display("old %0d", n);
  endtask
  always @* if ($time && q.size() && d.size()) hits++;
  initial begin
    #1 fork edit(q[0]); join_none
    #1 give(q);
    give(d);
    #2 $display("live %0d %0d hits %0d", q[0], d[0], hits);
    d[0] = 3;
    #1 $display("changed %0d hits %0d", d[0], hits);
  end
  // CHECK: old 7
  // CHECK-NEXT: live 1 1 hits 0
  // CHECK-NEXT: changed 3 hits 1
endmodule
