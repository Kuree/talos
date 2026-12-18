// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 12.4.2.1, 12.4.2.2: a unique, unique0 or priority violation
// in a task or function joins the violation report queue of the process that
// executes it. The report waits for the Observed region, and the process's
// next resumption flushes it, instead of being printed when it is detected.
// A function that $strobe or $monitor calls runs in the Postponed region,
// which may not schedule the Observed region (4.4.2.9), so its violations are
// printed when they are detected.

module top;
  int n;

  function automatic int pick(int v);
    unique if (v == 1) return 1;
    else if (v == 2) return 2;
    return 0;
  endfunction

  task automatic work(int v);
    priority case (v)
      1: n = 1;
      2: n = 2;
    endcase
    @(n);
  endtask

  function automatic int strobed(int v);
    unique case (v)
      1: return 1;
      2: return 2;
    endcase
    return 0;
  endfunction

  initial begin
    n = pick(n);
    work(n);
  end

  initial $strobe("%0d", strobed(n));
endmodule

// Each report evaluator matures the ticket it is given; with no process epoch
// to compare, the runtime queue of the executing process decides.
// CHECK-LABEL: simulation.func private @unit_0.violation.{{[0-9.]+}}(
// CHECK-SAME: %arg1: i64 {simulation.capture_kind = 1 : i32})
// CHECK-NOT: simulation.func
// CHECK: simulation.assert.deferred_mature %arg1
// CHECK-NOT: simulation.func
// CHECK: unique if violation: no match
// CHECK-NOT: simulation.func
// CHECK: simulation.display
// CHECK-LABEL: simulation.func private @unit_1.violation.{{[0-9.]+}}(
// CHECK-SAME: %arg1: i64 {simulation.capture_kind = 1 : i32})
// CHECK-NOT: simulation.func
// CHECK: simulation.assert.deferred_mature %arg1
// CHECK-NOT: simulation.func
// CHECK: priority case violation: no match
// CHECK-NOT: simulation.func
// CHECK: simulation.display

// The task queues its violation.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.display
// CHECK: %[[TASK:.+]] = simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.display
// CHECK: simulation.spawn @unit_1.violation.{{[0-9.]+}}(%arg0, %[[TASK]])

// So does the function, here inlined into the initial procedure.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.display
// CHECK: %[[FUNCTION:.+]] = simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.display
// CHECK: simulation.spawn @unit_0.violation.{{[0-9.]+}}(%arg0, %[[FUNCTION]])

// The function that $strobe calls, here inlined into its evaluator, prints its
// report at once.
// CHECK-LABEL: simulation.func private @unit_4.fork.
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK: unique case violation: no match
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK: simulation.display %arg0 to %{{.+}} <{scope = "top.strobed"
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK: simulation.func private @unit_4(
