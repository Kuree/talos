// RUN: talos -emit-sim %s -o - | FileCheck %s

// A call can request termination (IEEE 1800-2023 20.2). The other
// branch joins the path that already has a sample. One value supplies
// both the display and the wait for the next change (21.2.3).

// CHECK: simulation.monitor.current
// CHECK: simulation.termination.requested
// CHECK-NEXT: cf.cond_br %{{.*}}, ^[[END:bb[0-9]+]], ^[[SHOW:bb[0-9]+]]
// CHECK: ^[[SHOW]](%[[RESULT:[a-zA-Z0-9]+]]: i32
// CHECK: simulation.display {{.*}}, %[[RESULT]])
// CHECK-NEXT: simulation.suspend.observe %{{.*}}, %[[RESULT]]
// CHECK: ^[[END]]:
// CHECK-NEXT: simulation.return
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
