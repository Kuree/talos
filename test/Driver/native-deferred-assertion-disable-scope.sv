// RUN: talos -O3 %s -o %t.native
// RUN: %t.native > %t.native.out 2>&1
// RUN: FileCheck %s < %t.native.out
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode 2>&1 | diff -u %t.native.out -
// RUN: talos -O0 -emit-sim %s -o %t.mlir
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: FileCheck %s --check-prefix=SCOPE < %t.mlir

// IEEE 1800-2023 16.4.4: disabling the outermost scope of a procedure flushes
// its pending deferred assertion reports, from any process; disabling a task
// or an inner scope does not. The runtime is told which disables name an
// outermost scope rather than guessing from the disabled activation's
// position in the process's control stack. Timing controls open no scope, so
// a block behind stacked event controls is still the outermost one (9.4).
module native_deferred_assertion_disable_scope;
  logic a = 0, b = 0;
  task automatic wait_long;
    #5;
  endtask
  task automatic call_wait;
    begin : calling
      wait_long();
    end
  endtask
  task automatic quit;
    disable quit;
  endtask
  task automatic end_outer;
    disable by_task;
  endtask
  initial #1 a = 1;
  // Another process disables the task this procedure waits in.
  always @(a) begin
    in_task: assert #0 (a == 0) else $display("task-disable-kept");
    call_wait();
    $display("caller-resumed");
  end
  // The task disables itself.
  always @(a) begin
    self_task: assert #0 (a == 0) else $display("self-disable-kept");
    quit();
  end
  // Another process disables this procedure's outermost scope.
  always @(a) begin : by_other
    other_scope: assert #0 (a == 0) else $display("BAD-outer-disable-kept");
    #5;
  end
  // A task this procedure calls disables its outermost scope.
  always @(a) begin : by_task
    task_scope: assert #0 (a == 0) else $display("BAD-task-outer-disable-kept");
    if (a) end_outer();
  end
  // Another process disables an outermost scope behind two event controls.
  always @(a) @(b) begin : stacked
    stacked_scope: assert #0 (a == 0) else $display("BAD-stacked-disable-kept");
    #5;
  end
  initial begin
    #1;
    #0 disable wait_long;
    disable by_other;
  end
  initial begin
    #1;
    #0 b = 1;
    #0 disable stacked;
  end
  initial #10 $finish;
endmodule

// CHECK-DAG: caller-resumed
// CHECK-DAG: task-disable-kept
// CHECK-DAG: self-disable-kept
// CHECK-NOT: BAD-

// IR-DAG: simulation.control.disable {{[0-9]+}} <{hierarchical = true, outermost_scope}>
// IR-DAG: simulation.control.disable {{[0-9]+}} <{hierarchical = true}>{{$}}
// by_other, by_task and stacked, but neither task:
// SCOPE-COUNT-3: simulation.control.disable {{[0-9]+}} <{hierarchical = true, outermost_scope}>
// SCOPE-NOT: outermost_scope
