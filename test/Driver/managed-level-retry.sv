// RUN: talos -O3 --vpi=off --compile-threads=1 --dump-ir-before=talos-sim-mark-bounded-loops --dump-ir-path=%t.mlir %s -o %t
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: talos -O3 --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.3. Each retry follows the current object. A pulse
// that ends before the retry leaves the waiter blocked.
// IR-NOT: simulation.suspend.observe
// IR-COUNT-5: simulation.suspend.any
// IR-NOT: simulation.suspend.observe
// CHECK: queue 6
// CHECK-NEXT: array 8
// CHECK-NEXT: map 10
// CHECK-NEXT: flag 14
module top;
  // Nothing can fill this queue, so the process sleeps on (9.4.3).
  initial begin
    automatic int none[$];
    wait (none.size() > 0);
    $display("filled");
  end
  class Box;
    int q[$];
    bit flag;
  endclass
  Box x = new, y = new;
  bit a[];
  int m[int];
  initial begin
    #1;
    wait (x.q.size() > 1);
    $display("queue %0d", $time);
    wait (a.size() > 1 && a[1]);
    $display("array %0d", $time);
    wait (m.exists(3));
    $display("map %0d", $time);
    wait (x.flag);
    $display("flag %0d", $time);
  end
  initial begin
    #2 x = y;
    #2 y.q = '{1};
    #2 y.q.push_back(2);
    #1 a = new[2];
    #1 a[1] = 1;
    #1 m[0] = 1;
    #1 m[3] = 0;
    #1 y.flag <= 1;
    y.flag <= 0;
    #3 y.flag = 1;
    #1 $finish;
  end
endmodule
