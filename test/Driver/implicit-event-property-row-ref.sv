// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2, 13.5.2. Both rows belong to the property of the selected
// object. Writing through a ref does not replace that property.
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
    #1 $finish;
  end
endmodule
// CHECK: time 1 value 1
// CHECK-NEXT: time 3 value 2
