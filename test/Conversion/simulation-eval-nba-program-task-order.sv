// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 stop-after=lowering' | FileCheck %s
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3' | FileCheck %s --check-prefix=BACKEND --implicit-check-not='llvm.call @talos_rt_v1_scheduler_nba('

// IEEE 1800-2023 4.6(b), 10.4.2, 24.3.1: retain the program's Reactive
// owner and enqueue the task's NBA before the caller's next one. Without VPI
// the task is an ordinary call (13.3), inlined here; the caller's update
// cannot move ahead of the task's, which keeps its argument as the RHS.
// CHECK: simulation.func private @{{unit_[0-9]+}}({{.*}}home_region = 10 : i32{{.*}}simulation.hierarchical_name = "top.p"
// CHECK: simulation.suspend.edge
// CHECK-NOT: simulation.ref.store
// CHECK: %[[TASK:.*]] = simulation.logic.constant 60 : i8, 0 : i8
// CHECK-NOT: simulation.ref.store
// CHECK: %[[TASK_VALUE:.*]] = simulation.packed.unflatten %[[TASK]]
// CHECK: simulation.nba.enqueue %[[TASK_VALUE]] to
// CHECK-NOT: simulation.ref.store
// CHECK: %[[CALLER:.*]] = simulation.logic.constant -91 : i8, 0 : i8
// CHECK: %[[CALLER_VALUE:.*]] = simulation.packed.unflatten %[[CALLER]]
// CHECK-NEXT: simulation.nba.enqueue %[[CALLER_VALUE]] to
// CHECK-NOT: simulation.ref.store
// CHECK: {{^    }}}
//
// BACKEND-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(

`timescale 1ns/1ps
module top;
  bit clk = 0;
  logic [7:0] q = 0, r = 0;
  nba_task_program p();
  always #5 clk = !clk;
  always @(posedge clk) r <= q;
  task automatic put(input logic [7:0] value);
    q <= value;
  endtask
endmodule

program nba_task_program;
  initial forever begin
    @(posedge top.clk);
    top.put(8'h3c);
    top.q <= 8'ha5;
  end
endprogram
