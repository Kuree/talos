// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// RUN: talos --execution-tier=native -O1 --vpi=full %s -o %t/vpi
// RUN: %t/vpi | FileCheck %s

// wait_order takes events that a virtual interface or an object selects
// (IEEE 1800-2023 15.5.4, 25.9).

interface ifc;
  event first, second;
endinterface

module top;
  class C;
    event last;
  endclass
  ifc i0 (), i1 ();
  virtual ifc v = i0;
  C c = new;

  task automatic start();
    fork
      wait_order (v.first, v.second, c.last)
        $display("%0t in order", $time);
      else
        $display("%0t out of order", $time);
    join_none
    #1;
  endtask

  initial begin
    // CHECK: 3 in order
    start();
    -> i0.first;
    #1 -> i0.second;
    #1 -> c.last;
    // The events of the other instance do not count.
    // CHECK-NEXT: 6 out of order
    #1 start();
    -> i1.first;
    #1 -> i0.second;
    // CHECK-NEXT: 10 in order
    #1 v = i1;
    start();
    -> i1.first;
    -> i0.second;
    #1 -> i1.second;
    #1 -> c.last;
    #1 $finish(0);
  end
endmodule
