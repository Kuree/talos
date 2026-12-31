// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// 9.4.2.2, 13.5.2. An alias may modify an inner queue in place
// without replacing any handle along the path to it.
class Reader;
  task watch(const ref int rows[$][$]);
    forever @* $display("at %0d first %0d", $time, rows[0][0]);
  endtask
endclass
module top;
  int q[2][$][$];
  Reader r = new;
  task automatic edit(ref int row[$]);
    row.push_back(8);
  endtask
  initial #1 r.watch(q[0]);
  initial #0 forever @* $display("matrix %0d first %0d", $time, q[1][0][0]);
  initial begin
    q[0].push_back({1});
    q[0].push_back({2});
    q[1].push_back({3});
    #2 edit(q[0][1]);
    #1 edit(q[1][0]);
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-DAG: at 2 first 1
// CHECK-DAG: matrix 2 first 3
// CHECK: matrix 3 first 3
// CHECK-NEXT: done
