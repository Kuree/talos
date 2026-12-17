// RUN: talos -emit-sim %s -o - | FileCheck %s

// A user function in the arguments of $monitor may call $finish, so a
// termination poll follows the call (IEEE 1800-2023 20.2). The monitor ends at
// that poll; only the path that displays the values waits on their next
// change (21.2.3).

// CHECK: simulation.monitor.current
// CHECK: simulation.termination.requested
// CHECK-NEXT: cf.cond_br %{{.*}}, ^[[END:bb[0-9]+]], ^[[SHOW:bb[0-9]+]]
// CHECK: ^[[END]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[SHOW]]:
// CHECK: simulation.display
// CHECK-NEXT: simulation.suspend.observe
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
