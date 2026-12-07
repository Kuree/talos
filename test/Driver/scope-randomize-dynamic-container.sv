// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t --seed=5 | FileCheck %s

// Scope randomization can resize each named variable and jointly constrain
// its elements (18.4 and 18.12, lrm-2023.txt:34401–34405,36575–36582).
module top;
  class C;
    int items[$];
    task exercise();
      int data[] = '{9};
      int count;
      if (!std::randomize(data, count, items) with {
        count == 3;
        data.size() == count;
        items.size() == 2;
        foreach (data[i]) data[i] == i + 1;
        foreach (items[i]) items[i] == data[i] * 2;
      })
        $fatal(1, "scope container randomization failed");
      $display("count=%0d data=%0d:%0d,%0d,%0d items=%0d:%0d,%0d",
               count, data.size(), data[0], data[1], data[2],
               items.size(), items[0], items[1]);

      data = '{7, 7, 7, 7};
      items = '{8, 9, 13, 0};
      if (!std::randomize(data, items) with {
        data.size() inside {[2:3]};
        items.size() inside {[2:3]};
        items.size() == data.size();
        foreach (data[i]) data[i] inside {[10:12]};
        foreach (items[i]) items[i] inside {[20:23]};
      })
        $fatal(1, "scope container shrink failed");
      if (!(data.size() inside {[2:3]}) || items.size() != data.size())
        $fatal(1, "unexpected resized lengths");
      $display("shrank data=%0d items=%0d", data.size(), items.size());
      foreach (data[i]) begin
        if (!(data[i] inside {[10:12]}) || !(items[i] inside {[20:23]}))
          $fatal(1, "a retained element was outside the solved range");
        $display("element[%0d]=%0d,%0d", i, data[i], items[i]);
      end
    endtask
  endclass
  C fixture = new;
  initial begin
    fixture.exercise();
    $finish;
  end
endmodule

// CHECK: count=3 data=3:1,2,3 items=2:2,4
// CHECK-NEXT: shrank data=2 items=2
// CHECK-NEXT: element[0]=11,23
// CHECK-NEXT: element[1]=11,20
