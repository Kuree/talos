// RUN: talos-opt %s --test-talos-evaluation-storage -o /dev/null 2>&1 | FileCheck %s

// CHECK: root @eval_root reachable=[eval_root,helper]
// CHECK-NEXT: object tag=fresh private=true
// CHECK-NEXT: object tag=design_obj private=false

!c = !simulation.context
!cls = !simulation.class_handle<@Box>
!rcls = !simulation.ref<!cls>
module {
  simulation.design @eval_storage {
    simulation.scope.decl 0
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.storage.decl 0 in 0 : !cls design
    simulation.code_unit.decl 1 in 0 function hierarchy "eval_root"
    simulation.code_unit.decl 2 in 0 function hierarchy "helper"

    simulation.func @eval_root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> attributes {test.eval_root} {
      %fresh = simulation.class.alloc %ctx {test.tag = "fresh"} : !c -> !cls
      %slot = simulation.context.storage %ctx[0] : !rcls
      %loaded = simulation.ref.load %slot {test.tag = "design_obj"} : !rcls -> !cls
      simulation.call @helper(%ctx, %fresh) : (!c, !cls) -> ()
      simulation.return
    }

    simulation.func @helper(%ctx: !c {simulation.capture_kind = 0 : i32}, %obj: !cls {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
  }
}
