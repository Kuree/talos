// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --encode-talos-sim-to-bytecode -o /dev/null

// wait(q.size()) watches replacement and in-place mutation (9.4.3).
// Every wake goes back through both the load and the predicate.
// CHECK-LABEL: simulation.func private @unit_
// CHECK: ^[[RETRY:bb[0-9]+]]{{.*}}:
// CHECK: %[[VALUE:.*]] = simulation.ref.load %[[CELL:arg[0-9]+]]
// CHECK: simulation.container.size %[[VALUE]]
// CHECK: %[[WATCH:.*]] = simulation.managed.watch container_size %[[VALUE]]
// CHECK: cf.cond_br
// CHECK-NOT: simulation.observer.bind
// CHECK: simulation.suspend.any %[[CELL]], %[[WATCH]] edges [0, 0] to ^[[RETRY]]
// CHECK-SAME: schedule.condition_wait

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 7 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "size",
              constraint_restrictions = [], defaulted_arguments = array<i64: 0>,
              has_inline_constraints = false, has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false,
              is_super_class = false, is_system_call = true,
              node_id = 8 : i64, semantic_type = !int, subroutine_kind = 0 : i32,
              system_library_cell = "work.$unit", system_scope_path = "top",
              system_scope_symbol = @s1.$root::@s3.top::@s4.top
            }> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> {}
            }
            talos.sv.statement.empty <{node_id = 10 : i64}> {}
          }
        }
      }
    }
  }
}
