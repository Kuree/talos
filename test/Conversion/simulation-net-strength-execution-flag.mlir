// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off}),encode-talos-sim-to-bytecode{vpi=off})' | FileCheck %s

// The runtime keeps the strengths that a net with a delay has taken only in a
// design that can show them (IEEE 1800-2023 21.2.1.4, 28.16).

!ctx = !simulation.context
!bit = !simulation.logic<1>

// CHECK: runtime.execution_flags = #runtime.execution_flags<{{.*}}shows_net_strengths>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  simulation.design @shows {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!bit>
      %value = simulation.net.read %net : !simulation.net<!bit> -> !bit
      %channel = arith.constant 1 : i32
      %format = simulation.bytes.constant "%b %v"
      simulation.display %ctx to %channel(%format, %value, %value, %net) newline = true radix = <decimal> flags = [0, 0, 2048] : !simulation.bytes, !bit, !bit, !simulation.net<!bit>
      simulation.return
    }
  }
}

// -----

!ctx = !simulation.context
!bit = !simulation.logic<1>

// The net of a %b shows no strength.
// CHECK: module attributes
// CHECK-NOT: shows_net_strengths
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  simulation.design @shows_value {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!bit>
      %value = simulation.net.read %net : !simulation.net<!bit> -> !bit
      %channel = arith.constant 1 : i32
      %format = simulation.bytes.constant "%b"
      simulation.display %ctx to %channel(%format, %value, %net) newline = true radix = <decimal> flags = [0, 2048] : !simulation.bytes, !bit, !simulation.net<!bit>
      simulation.return
    }
  }
}
