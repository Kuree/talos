// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @container_operands {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.insert"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.assoc"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.default"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.tryput"
    simulation.func @insert(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.queue<!simulation.logic<1>, 0>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      %i = arith.constant 0 : i64
      simulation.queue.insert %one into %obj[%i] :
          !simulation.queue<!simulation.logic<1>, 0>, !simulation.logic<1>
      simulation.return
    }
    simulation.func @assoc(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.assoc_array<i32, !simulation.logic<1>, true, false>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      %i = arith.constant 0 : i32
      simulation.assoc.write %obj, %i, %one :
          (!simulation.assoc_array<i32, !simulation.logic<1>, true, false>, i32, !simulation.logic<1>) -> ()
      simulation.return
    }
    simulation.func @default(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.assoc_array<i32, !simulation.logic<1>, true, false>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.assoc.set_default %obj, %one :
          (!simulation.assoc_array<i32, !simulation.logic<1>, true, false>, !simulation.logic<1>) -> ()
      simulation.return
    }
    simulation.func @tryput(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.mailbox<!simulation.logic<1>>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      %ok = simulation.mailbox.try_put %obj, %one :
          (!simulation.mailbox<!simulation.logic<1>>, !simulation.logic<1>) -> i1
      simulation.return
    }
  }
}

// Each four-state element descriptor requires an unknown plane for a known value.
// CHECK-LABEL: simulation.func @insert
// CHECK-SAME: runtime.bytecode_two_state_logic_registers = 0 : i32
// CHECK-LABEL: simulation.func @assoc
// CHECK-SAME: runtime.bytecode_two_state_logic_registers = 0 : i32
// CHECK-LABEL: simulation.func @default
// CHECK-SAME: runtime.bytecode_two_state_logic_registers = 0 : i32
// CHECK-LABEL: simulation.func @tryput
// CHECK-SAME: runtime.bytecode_two_state_logic_registers = 0 : i32
