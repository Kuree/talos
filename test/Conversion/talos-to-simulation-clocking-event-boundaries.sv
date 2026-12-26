// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.10, 14.11: whether this time step's clocking block event
// is still to come is known while compiling only when every path to @(cb) or
// ##0 comes from the clocking event itself, or every one from the block event,
// with no suspension between. Otherwise the runtime tells: where the paths
// disagree, after a wait statement, a task call or a fork, and in a task.

// A ##0 in a task: its caller is not known.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.clocking_block_event.occurred posedge
// CHECK: simulation.clocking_block_event.pending posedge
// A task runs in the region of its caller, Reactive for a program (24.3.1),
// so its @(cb) after the clocking event asks too.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.edge posedge %{{.+}} {{.*}}{schedule.procedural_event_wait
// CHECK-NEXT: ^{{bb[0-9]+}}({{.*}}):
// CHECK-NEXT: simulation.clocking_block_event.pending posedge
// The second @(cb) follows the plain edge on one path and the block event on
// the other.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.suspend.edge posedge %{{.+}} {{.*}}{schedule.procedural_event_wait
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK: ^{{bb[0-9]+}}: {{.*}}2 preds
// CHECK-NEXT: simulation.clocking_block_event.pending posedge
// A wait statement continues without suspension when its condition holds.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: cf.cond_br %{{.+}}, ^[[HOLDS:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: simulation.suspend.change {{.*}}schedule.condition_wait
// CHECK-NEXT: ^[[HOLDS]]:
// CHECK-NEXT: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK: simulation.task.call @unit_2
// CHECK: simulation.clocking_block_event.occurred posedge
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.suspend.join
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: simulation.clocking_block_event.pending posedge
// Woken by the clocking event itself, @(cb) waits for this time step's block
// event, for zero time; then the event has occurred and ##0 continues.
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[WOKE:bb[0-9]+]] {{.*}}{schedule.procedural_event_wait
// CHECK-NEXT: ^[[WOKE]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[DONE:bb[0-9]+]] <{resume_region = 9 : i32
// CHECK-NEXT: ^[[DONE]]:
// CHECK-NEXT: simulation.return

module top;
  bit clk = 0, sel, rdy;
  default clocking cb @(posedge clk); endclocking
  task automatic zero(); ##0; endtask
  task automatic pause(); #3; endtask
  task automatic step(); @(posedge clk); @(cb); endtask
  initial begin sel = $test$plusargs("sel"); if (sel) @(posedge clk); else @(cb); @(cb); end
  initial begin @(posedge clk); wait (rdy); @(cb); end
  initial begin @(posedge clk); pause(); ##0; end
  initial begin @(posedge clk); fork #2; join; @(cb); end
  initial begin @(posedge clk); zero(); end
  initial begin @(posedge clk); @(cb); ##0; end
  initial step();
endmodule
