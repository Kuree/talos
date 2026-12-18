// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 13.4.2 and 6.17: the return variable of a static function
// is static, and it starts as a new event. A call of a static function whose
// body does not name it returns that one event, so every call returns the
// same event. An automatic function's return variable is made at each call,
// and so is its event.

module top;
  function event f(); endfunction
  function automatic event h(); endfunction
  event a, b;
  initial begin
    a = f();
    b = h();
  end
endmodule

// CHECK: simulation.storage.decl [[RESULT:[0-9]+]] in {{[0-9]+}} : !simulation.event design hierarchy "top.f.f"
// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: %[[STATIC:.*]] = simulation.context.storage %arg0{{\[}}[[RESULT]]{{\]}} : !simulation.ref<!simulation.event>
// CHECK-NEXT: %[[EVENT:.*]] = simulation.event.create
// CHECK-NEXT: simulation.ref.store %[[EVENT]] to %[[STATIC]]
// CHECK: simulation.spawn @[[INITIAL:[^(]*]](
// CHECK: simulation.func private @[[INITIAL]](
// CHECK: %[[RESULT_REF:.*]] = simulation.context.storage %arg0{{\[}}[[RESULT]]{{\]}} : !simulation.ref<!simulation.event>
// CHECK: %[[F:.*]] = simulation.ref.load %[[RESULT_REF]] : !simulation.ref<!simulation.event> -> !simulation.event
// CHECK: simulation.ref.store %[[F]] to %arg1
// CHECK: %[[H:.*]] = simulation.event.create
// CHECK: simulation.ref.store %[[H]] to %arg2
