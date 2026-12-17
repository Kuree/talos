// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' -o %t
// RUN: FileCheck %s < %t
// RUN: talos-opt %t --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

module {
  simulation.design @control_capture {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "control_capture.process"
    simulation.code_unit.decl 2 in 0 initial hierarchy "control_capture.joined"
    simulation.func @process(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %input: i32 {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %live = arith.addi %input, %input : i32
      %body_only = arith.muli %input, %input : i32
      %control = simulation.control.enter 7
      simulation.control.boundary %control resume ^exit body ^body
    ^body:
      simulation.file.flush %ctx, %body_only : (!simulation.context, i32) -> ()
      simulation.control.leave %control
      cf.br ^exit
    ^exit:
      simulation.file.flush %ctx, %live : (!simulation.context, i32) -> ()
      simulation.return
    }

    // `r = acc; begin : b acc += in; disable b; end`: the resume argument
    // joins acc's value at the block entry with the value the body computed
    // (IEEE 1800-2023 9.6.2). It is not a restored copy of the entry value, so
    // r keeps a lane of its own.
    simulation.func @joined(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %input: i32 {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %entry_value = arith.addi %input, %input : i32
      %control = simulation.control.enter 8
      simulation.control.boundary %control resume ^exit(%entry_value : i32) body ^body
    ^body:
      %next = arith.muli %entry_value, %input : i32
      simulation.control.disable 8 activation %control
      cf.br ^exit(%next : i32)
    ^exit(%acc: i32):
      simulation.file.flush %ctx, %entry_value : (!simulation.context, i32) -> ()
      simulation.file.flush %ctx, %acc : (!simulation.context, i32) -> ()
      simulation.return
    }
  }
}
// CHECK-LABEL: simulation.func @process
// CHECK: %[[LIVE:.*]] = arith.addi
// CHECK: %[[BODY:.*]] = arith.muli
// CHECK: %[[CONTROL:.*]] = simulation.control.enter 7
// CHECK: simulation.control.boundary %[[CONTROL]] resume ^[[EXIT:bb[0-9]+]](%[[LIVE]] : i32) body ^[[BODYBLOCK:bb[0-9]+]]
// CHECK: ^[[BODYBLOCK]]:
// CHECK: simulation.file.flush %{{.*}}, %[[BODY]]
// CHECK: simulation.control.leave %[[CONTROL]]
// CHECK: cf.br ^[[EXIT]](%[[LIVE]] : i32)
// CHECK: ^[[EXIT]](%[[RESTORED:.*]]: i32):
// CHECK: simulation.file.flush %{{.*}}, %[[RESTORED]]

// CHECK-LABEL: simulation.func @joined
// CHECK: %[[ENTRY:.*]] = arith.addi
// CHECK: simulation.control.boundary %{{.*}} resume ^[[EXIT:bb[0-9]+]](%[[ENTRY]], %[[ENTRY]] : i32, i32) body
// CHECK: %[[NEXT:.*]] = arith.muli %[[ENTRY]]
// CHECK: cf.br ^[[EXIT]](%[[NEXT]], %[[ENTRY]] : i32, i32)
// CHECK: ^[[EXIT]](%[[ACC:.*]]: i32, %[[R:.*]]: i32):
// CHECK-NEXT: simulation.file.flush %{{.*}}, %[[R]]
// CHECK-NEXT: simulation.file.flush %{{.*}}, %[[ACC]]
