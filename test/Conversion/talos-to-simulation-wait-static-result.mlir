// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Falling through reads the result even without a named read. A wait
// needs its storage as a dependency (9.4.3, 13.4.1).
// CHECK: simulation.storage.decl [[ID:[0-9]+]] {{.*}}"top.f.f"
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[R:arg[0-9]+]]: !simulation.ref<i1> {{.*}}simulation.descriptor_id = [[ID]] : i64
// CHECK: simulation.observer.bind {{.*}}values({{.*}}%[[R]]{{.*}})
// CHECK: simulation.suspend.observe

!b = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.subroutine @f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 4 : i64, return_variable_path = "top.f.f", return_variable_symbol = @r::@top::@body::@f::@ret, semantic_type = !talos.subroutine<(!b) -> !b, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 5 : i64}> {
            talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.f.n", referenced_symbol = @r::@top::@body::@f::@n, semantic_type = !b}> {}
            talos.sv.statement.return <{node_id = 7 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 8 : i64, semantic_type = !b}> {}
            }
          }
          talos.sv.symbol.formal_argument @n <{direction = 0 : i32, hierarchical_name = "top.f.n", lifetime = 1 : i32, name = "n", node_id = 9 : i64, semantic_type = !b}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 10 : i64, semantic_type = !b}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.wait <{node_id = 12 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "top.f", referenced_symbol = @r::@top::@body::@f, semantic_type = !b, subroutine_kind = 0 : i32}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !b}> {}
            }
            talos.sv.statement.empty <{node_id = 15 : i64}> {}
          }
        }
      }
    }
  }
}
