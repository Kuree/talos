// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' \
// RUN:   | FileCheck %s --check-prefix=LOWER
// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)),convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)),encode-talos-sim-to-bytecode,test-talos-print-bytecode{state=true})' \
// RUN:   -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=BYTECODE

// IEEE 1800-2017 6.8 and 29.3.2-29.3.4: a sequential UDP's output is its
// variable state, whose default is X unless an explicit known initializer
// changes it. The initial driver contribution must therefore be X, not the
// ordinary undriven Z sentinel.

!logic1 = !talos.integral<1, false, true, 0 : 0, logic>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @sequential_udp_default_state {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.udp"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design

    simulation.func @udp(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %input: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %out: !simulation.driver<!simulation.logic<1>>
            {simulation.capture_kind = 5 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          schedule.primitive_name = "udp_default_x",
          simulation.udp_metadata = #simulation.udp<name = "udp_default_x", ports = ["out", "input"], portDirections = [2, 0], sequential = true, edgeSensitive = false,
                      rows = [#simulation.udp_row<inputs = "?", state = "?", output = "-", edge = false>]>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.input", argument = 1, kind = direct, copyOut = false>,
                      #simulation.argument_binding<path = "top.out", argument = 2, kind = lvalue_only, copyOut = false>]
        } {
      talos.sv.expression.assignment <{
          assignment_kind = 0 : i32, node_id = 1 : i64,
          semantic_type = !logic1}> {
        talos.sv.expression.named_value <{
            node_id = 2 : i64, referenced_path = "top.out",
            referenced_symbol = @out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{
            node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{
          node_id = 4 : i64, referenced_path = "top.input",
          referenced_symbol = @input, semantic_type = !logic1}> {}
      simulation.return
    }
  }
}

// LOWER: simulation.driver.drive_changed {{.*}} {simulation.initial_driver_x}

// Independently addressable storage, net, and driver roots occupy separate
// bytes. The unresolved net is Z; the storage and certified UDP driver are X.
// NATIVE: llvm.mlir.global internal constant @__talos_state_initializers_v1(dense<[0, 1, 0, 1, 8, 1, 1, 1, 16, 1, 0, 1]> : tensor<12xi64>)
// NATIVE: llvm.mlir.global internal @__talos_state_unknown()
// NATIVE: llvm.mlir.global internal @__talos_state_value()

// BYTECODE: kind=driver flags=17337
