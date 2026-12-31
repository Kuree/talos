// RUN: talos --vpi=full -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=full opt-level=0' \
// RUN:   | FileCheck %s --implicit-check-not=vpi_frame_instrumentation
// RUN: talos --vpi=full -DREFUSED -emit-slang %s | not talos-opt \
// RUN:   --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' \
// RUN:   -o /dev/null 2>&1 | FileCheck %s --check-prefix=REFUSED
// RUN: not talos --vpi=full -DVALUE -emit-slang %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=VALUE
// RUN: not talos --vpi=off -emit-slang %s -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=OFF

// IEEE 1800-2023 36.9.1: a VPI startup routine registers a user-defined system
// task when the simulator starts. Compiling for VPI, the call of an unknown
// system task becomes a call site with a dense slot that the runtime binds at
// startup; the call does not evaluate its arguments (37.42 detail 7).

// The call site and each argument (37.42): an ordinary variable, a string
// literal (detail 8: vpiConstant of vpiConstType vpiStringConst, "ab" =
// 'h6162 = 24930), an omitted argument (vpiOperation, vpiOpType vpiNullOp 36),
// and null (vpiConstant, vpiConstType vpiNullConst; a source-only constant).
// A scope argument names the enclosing module instance (23.8).
// CHECK: simulation.vpi_object.anchor @[[TOP:[_a-z0-9]+]] id {{[0-9]+}} type 32 {{.*}} hierarchy "top"
// CHECK: simulation.statement.decl [[OUTER:[0-9]+]] in {{[0-9]+}} scope 1 type 33 name "outer"
// CHECK: simulation.statement.decl [[INNER:[0-9]+]] in {{[0-9]+}} scope 1 type 33 parent [[OUTER]] name "inner"
// CHECK: simulation.vpi_call.decl {{.*}} type 57 name "$t" {{.*}}<{user_task_slot = 0 : i32}>
// CHECK: simulation.vpi_call.decl {{.*}} type 57 name "$display" statement {{[0-9]+}} within {{[0-9]+}}
// CHECK-NOT: user_task_slot
// CHECK: simulation.vpi_call.decl @[[CALL:[_a-z0-9]+]] {{.*}} type 57 name "$t" {{.*}}<{user_task_slot = 1 : i32}>
// CHECK: simulation.vpi_call.decl @[[SCOPE:[_a-z0-9]+]] {{.*}} type 57 name "$t" {{.*}}<{user_task_slot = 2 : i32}>
// A user-defined system task may be called wherever a void function call may
// (36.5): also as a for-loop step (12.7.1) and as a sequence match item (16.11).
// CHECK: simulation.vpi_call.decl {{.*}} type 57 name "$step" {{.*}}<{user_task_slot = {{[0-9]+}} : i32}>
// CHECK: simulation.vpi_call.decl {{.*}} type 57 name "$mark" <{is_match_item, user_task_slot = {{[0-9]+}} : i32}>
// CHECK: simulation.vpi_local.decl @[[X:[_a-z0-9]+]] {{.*}} hierarchy "top.outer.x"
// CHECK: simulation.vpi_local.decl @[[Z:[_a-z0-9]+]] {{.*}} hierarchy "top.outer.inner.z"
// CHECK: simulation.vpi_expression.decl {{.*}} type 7 in 1 owned_by <kind = symbol, symbol = @[[CALL]]> selector 89 iterate ordinal 1 : {{.*}}value = [24930 : i16, 0 : i16]{{.*}} {simulation.vpi_string_constant}
// CHECK: simulation.vpi_expression.decl {{.*}} type 39 in 1 owned_by <kind = symbol, symbol = @[[CALL]]> selector 89 iterate ordinal 2 <{op_type = 36 : i32, source_only}>
// CHECK: simulation.vpi_expression.decl {{.*}} type 7 in 1 owned_by <kind = symbol, symbol = @[[CALL]]> selector 89 iterate ordinal 3 <{source_flags = 512 : i32, source_only}>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[CALL]]> selector 89 iterate ordinal 0 to <kind = symbol, symbol = @[[X]]>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[CALL]]> selector 89 iterate ordinal 4 to <kind = symbol, symbol = @[[Z]]>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SCOPE]]> selector 89 iterate ordinal 0 to <kind = symbol, symbol = @[[TOP]]>

// 9.2.2.2.1: "The arguments of the task calls are added to the sensitivity
// list" of an always_comb. The call publishes no frame: nothing it names is
// automatic. The application can read and write arbitrary signals in
// addition to the arguments that determine sensitivity.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown,
// CHECK-SAME: #schedule.effect<effect = write, resource = unknown, target = unknown,
// CHECK-SAME: #schedule.effect<effect = watch, {{.*}} descriptor = 0, {{.*}}>, #schedule.effect<effect = watch, {{.*}} descriptor = 1,
// CHECK-NOT: simulation.vpi.frame
// CHECK: simulation.vpi.user_system_task %arg0 slot 0
// CHECK-NEXT: simulation.termination.requested
// CHECK: simulation.suspend.any %arg1, %arg2

// The application may read the automatic variables the arguments name while
// calltf runs (37.43), so exactly this call publishes their frames, outermost
// first; the $display call publishes none.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.display
// CHECK-NOT: simulation.vpi.frame
// CHECK: [[ROOT:%.+]] = simulation.vpi.frame.enter %arg0 unit {{[0-9]+}}{{$}}
// CHECK-NEXT: [[FX:%.+]] = simulation.vpi.frame.enter %arg0 unit {{[0-9]+}} within [[OUTER]]
// CHECK-NEXT: simulation.vpi.frame.bind %arg0, [[XREF:%.+]] to @[[X]]
// CHECK-NEXT: [[FZ:%.+]] = simulation.vpi.frame.enter %arg0 unit {{[0-9]+}} within [[INNER]]
// CHECK-NEXT: simulation.vpi.frame.bind %arg0, [[ZREF:%.+]] to @[[Z]]
// CHECK-NEXT: simulation.vpi.user_system_task %arg0 slot 1
// CHECK-NEXT: simulation.vpi.frame.leave %arg0, [[FZ]] observing([[ZREF]] :
// CHECK-NEXT: simulation.vpi.frame.leave %arg0, [[FX]] observing([[XREF]] :
// CHECK-NEXT: simulation.vpi.frame.leave %arg0, [[ROOT]]{{$}}
// CHECK-NEXT: simulation.termination.requested
// CHECK-NOT: simulation.vpi.frame
// CHECK-LABEL: simulation.func private @unit_2(

// The loop variable of the for-step call is automatic (12.7.1).
// CHECK: [[LOOP:%.+]] = simulation.vpi.frame.enter %arg0 unit {{[0-9]+}}{{$}}
// CHECK-NEXT: [[FI:%.+]] = simulation.vpi.frame.enter %arg0 unit {{[0-9]+}} within {{[0-9]+}}
// CHECK-NEXT: simulation.vpi.frame.bind %arg0, [[IREF:%.+]] to
// CHECK-NEXT: simulation.vpi.user_system_task %arg0 slot
// CHECK-NEXT: simulation.vpi.frame.leave %arg0, [[FI]] observing([[IREF]] :
// CHECK-NEXT: simulation.vpi.frame.leave %arg0, [[LOOP]]{{$}}

// 9.4.2.2: the variables "in subroutine calls" join the implicit event list
// of @*, so the call's argument b wakes the process.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown,
// CHECK-SAME: #schedule.effect<effect = write, resource = unknown, target = unknown,
// CHECK-SAME: #schedule.effect<effect = watch, {{.*}} descriptor = 1, {{.*}} trigger = change>]
// CHECK: simulation.suspend.change %arg1
// CHECK: simulation.vpi.user_system_task %arg0 slot

// VPI refuses a side-effecting call when the application would need to
// evaluate it at read time (37.42 detail 7).
// REFUSED-DAG: error: argument 1 of user-defined system task '$t' has no VPI representation
// REFUSED-DAG: error: argument 2 of user-defined system task '$t' contains a function call, which VPI cannot evaluate when the application reads the argument

// The name is a system task: it has no value (user-defined system functions
// are not supported yet).
// VALUE: error: value of type 'void' cannot be assigned to type 'int'
// VALUE: error: void casting is only allowed for function calls

// Without VPI no startup routine can register the name.
// OFF: error: unknown system name '$t'

module top;
`ifdef REFUSED
  struct packed { logic [3:0] f; } st;
  int associative[int];
  int counter;
  function int increment();
    return ++counter;
  endfunction
  initial begin
    $t(associative[1]);
    $t(st, increment());
  end
`elsif VALUE
  int value;
  initial begin
    $t(value);
    value = $t(value);
    void'($t(value));
  end
`else
  logic [3:0] a, b;
  always_comb $t(a, b);
  initial begin : outer
    automatic int x = 1;
    $display("x=%0d", x);
    begin : inner
      automatic int z = 3;
      $t(x, "ab", , null, z);
    end
    $t(top);
  end
  logic clk;
  initial for (int i = 0; i < 2; $step(i))
    ;
  assert property (@(posedge clk) (a[0], $mark(a)) |-> 1);
  always @* $t(b);
`endif
endmodule
