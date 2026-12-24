// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg)))' | FileCheck %s

// IEEE 1800-2023 9.6.2: a disable of a named block resumes the process after
// the block, where the values from before it are restored from the frame. The
// header of the inner loop branches to the loop's body and to the named block,
// and both edges receive such values. Operands added to the edge to the body
// do not move those of the edge to the block: each argument of the block's
// boundary keeps the value of its own variable.

// CHECK-LABEL: simulation.func private @lanes
// CHECK: ^[[MIDDLE:bb[0-9]+]](%[[J:[0-9]+]]: i32, %[[Y:[0-9]+]]: i32, %[[I:[0-9]+]]: i32):
// CHECK: cf.cond_br %{{.*}}, ^[[INNER:bb[0-9]+]](%{{.*}}, %[[I]], %[[Y]], %[[J]] : i32, i32, i32, i32), ^{{.*}}(%[[I]], %[[Y]] : i32, i32)
// CHECK: ^[[INNER]](%[[K:[0-9]+]]: i32, %[[INNER_I:[0-9]+]]: i32, %[[INNER_Y:[0-9]+]]: i32, %[[INNER_J:[0-9]+]]: i32):
// CHECK: cf.cond_br %{{.*}}, ^[[STEP:bb[0-9]+]](%[[INNER_I]], %[[K]], %[[INNER_Y]], %[[INNER_J]] : i32, i32, i32, i32), ^[[BLOCK:bb[0-9]+]](%[[INNER_Y]], %[[INNER_I]], %[[INNER_J]] : i32, i32, i32)
// CHECK: ^[[STEP]](%[[STEP_I:[0-9]+]]: i32, %{{.*}}: i32, %[[STEP_Y:[0-9]+]]: i32, %[[STEP_J:[0-9]+]]: i32):
// CHECK: cf.br ^[[INNER]](%{{.*}}, %[[STEP_I]], %[[STEP_Y]], %[[STEP_J]] : i32, i32, i32, i32)
// CHECK: ^[[BLOCK]](%[[BLOCK_Y:[0-9]+]]: i32, %[[BLOCK_I:[0-9]+]]: i32, %[[BLOCK_J:[0-9]+]]: i32):
// CHECK: simulation.control.boundary %{{.*}} resume ^{{.*}}(%[[BLOCK_Y]], %[[BLOCK_I]], %[[BLOCK_J]] : i32, i32, i32)

module {
  simulation.design @branch_lanes {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"

    simulation.func private @lanes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %zero = arith.constant 0 : i32
      %square = arith.muli %a, %a : i32
      cf.br ^outer(%zero, %square : i32, i32)
    ^outer(%i: i32, %y: i32):
      %three = arith.constant 3 : i32
      %more_outer = arith.cmpi slt, %i, %three : i32
      %first = arith.constant 0 : i32
      cf.cond_br %more_outer, ^middle(%first, %y, %i : i32, i32, i32), ^done
    ^done:
      simulation.return
    ^middle(%j: i32, %middle_y: i32, %middle_i: i32):
      %limit = arith.constant 3 : i32
      %more_middle = arith.cmpi slt, %j, %limit : i32
      cf.cond_br %more_middle, ^inner(%first : i32), ^next(%middle_i, %middle_y : i32, i32)
    ^next(%next_i: i32, %next_y: i32):
      %one = arith.constant 1 : i32
      %i1 = arith.addi %next_i, %one : i32
      cf.br ^outer(%i1, %next_y : i32, i32)
    ^inner(%k: i32):
      %bound = arith.constant 3 : i32
      %more_inner = arith.cmpi slt, %k, %bound : i32
      cf.cond_br %more_inner, ^step, ^block(%middle_y, %middle_i, %j : i32, i32, i32)
    ^step:
      %inc = arith.constant 1 : i32
      %k1 = arith.addi %k, %inc : i32
      cf.br ^inner(%k1 : i32)
    ^block(%block_y: i32, %block_i: i32, %block_j: i32):
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^resume(%block_y, %block_i, %block_j : i32, i32, i32) body ^body
    ^body:
      %selected = simulation.control.disable_selected 1 <{hierarchical = true}>
      %match = simulation.control.match %selected, %activation
      cf.cond_br %match, ^resume(%block_y, %block_i, %block_j : i32, i32, i32), ^other
    ^other:
      simulation.return
    ^resume(%after_y: i32, %after_i: i32, %after_j: i32):
      %inc_j = arith.constant 1 : i32
      %j1 = arith.addi %after_j, %inc_j : i32
      cf.br ^middle(%j1, %after_y, %after_i : i32, i32, i32)
    }
  }
}
