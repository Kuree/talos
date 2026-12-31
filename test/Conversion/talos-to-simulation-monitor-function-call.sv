// RUN: talos -emit-sim %s -o - | FileCheck %s

// A call can request termination (IEEE 1800-2023 20.2). Otherwise one value
// supplies both the display and the wait for the next change (21.2.3). The call
// has no effect, so the monitor keeps no value from the comparison.

// CHECK: simulation.monitor.current
// CHECK-NOT: simulation.ref.store
// CHECK: %[[RESULT:[a-zA-Z0-9]+]] = arith.addi
// CHECK-NEXT: simulation.termination.requested
// CHECK-NEXT: cf.cond_br %{{.*}}, ^[[END:bb[0-9]+]], ^[[SHOW:bb[0-9]+]]
// CHECK-NEXT: ^[[END]]:
// CHECK-NEXT: simulation.return
// CHECK-NEXT: ^[[SHOW]]:
// CHECK: simulation.display {{.*}}, %[[RESULT]])
// CHECK-NEXT: simulation.suspend.observe %{{.*}}, %[[RESULT]]
module top;
  int sel = 1;
  function automatic int next(int x);
    return x + 1;
  endfunction
  initial $monitor("%0t %0d", $time, next(sel));
  initial begin
    #1 sel = 2;
    #1 $finish;
  end
endmodule
