// RUN: talos -emit-sim %s -o - | FileCheck %s

// A call can request termination (IEEE 1800-2023 20.2). Otherwise the call is
// evaluated once: its value is compared with the one of the last line, displayed,
// and kept for the next comparison (21.2.3).

// CHECK: simulation.monitor.current
// CHECK: %[[RESULT:[a-zA-Z0-9]+]] = arith.addi
// CHECK-NEXT: simulation.termination.requested
// CHECK-NEXT: cf.cond_br %{{.*}}, ^[[END:bb[0-9]+]], ^[[SHOW:bb[0-9]+]]
// CHECK-NEXT: ^[[END]]:
// CHECK-NEXT: simulation.return
// CHECK-NEXT: ^[[SHOW]]:
// CHECK-NEXT: %[[QUIET:.+]] = simulation.monitor.changed values(%[[RESULT]] : i32)
// CHECK-NEXT: cf.cond_br %[[QUIET]], ^[[WAIT:bb[0-9]+]], ^[[LINE:bb[0-9]+]]
// CHECK-NEXT: ^[[LINE]]:
// CHECK-NOT: arith.addi
// CHECK: simulation.display {{.*}}, %[[RESULT]])
// CHECK-NEXT: cf.br ^[[WAIT]]
// CHECK-NEXT: ^[[WAIT]]:
// CHECK: simulation.suspend.observe %{{.*}} conditions 0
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
