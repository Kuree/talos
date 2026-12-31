// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2, 25.9, 13.5.2. Traverse all rows of the property, but
// only through the handle of the currently selected instance.
class C;
  int q[$][$];
endclass
interface bus;
  C h = new;
endinterface
module top;
  bus a(), b();
  virtual bus v;
  int z;
  task automatic edit(ref int row[$]);
    row[0]++;
  endtask
  initial #0 forever @* begin
    if (v != null) z = v.h.q[0][0];
    $display("event %0d", $time);
  end
  initial begin
    a.h.q.push_back({1});
    b.h.q.push_back({2});
    b.h.q.push_back({3});
    #1 v = b;
    #1 edit(a.h.q[0]);
    #1 edit(b.h.q[1]);
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK: event 1
// CHECK-NEXT: event 3
// CHECK-NEXT: done
