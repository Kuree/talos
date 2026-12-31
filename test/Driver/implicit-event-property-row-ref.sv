// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Editing either row leaves the named handle unchanged.
class C;
  int q[2][$];
endclass
module top;
  C a = new, b = new;
  task automatic edit(ref int row[$]);
    row[0]++;
  endtask
  initial #0 forever @* $display("time %0d value %0d", $time, a.q[0][0]);
  initial begin
    a.q[0] = {1};
    a.q[1] = {2};
    b.q[1] = {3};
    #1 edit(a.q[1]);
    #1 edit(b.q[1]);
    #1 edit(a.q[0]);
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: done
