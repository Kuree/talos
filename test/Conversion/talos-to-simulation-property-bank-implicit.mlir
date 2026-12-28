// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 13.5.2. always_comb n = f(o.q[2]) watches the
// property and the queue it selects, not the other 64 queues.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[Q:.*]] = simulation.aggregate.extract %{{.*}}[2]
// CHECK: simulation.call @unit_0(
// CHECK: %[[FIELD:.*]] = simulation.managed.watch field
// CHECK-NEXT: %[[QUEUE:.*]] = simulation.managed.watch container_size %[[Q]]
// CHECK-NEXT: simulation.suspend.any %arg1, %[[FIELD]], %[[QUEUE]] edges [0, 0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!int, 0>
!bank = !talos.ranged_unpacked_array<0 : 64 x !q>
!obj = !talos.class_handle<@root::@body::@C>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.class_type @C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 4 : i64, semantic_type = !obj}> {
          talos.sv.symbol.class_property @q <{hierarchical_name = "top.C::q", name = "q", node_id = 5 : i64, semantic_type = !bank}> {}
        }
        talos.sv.symbol.variable @o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 6 : i64, semantic_type = !obj}> {}
        talos.sv.symbol.variable @n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 30 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @f <{hierarchical_name = "top.f", name = "f", node_id = 7 : i64, return_variable_path = "top.f.f", return_variable_symbol = @root::@i::@body::@f::@result, semantic_type = !talos.subroutine<(!q) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 20 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 21 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top.f", system_scope_symbol = @root::@i::@body::@f}> {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.f.a", referenced_symbol = @root::@i::@body::@f::@a, semantic_type = !q}> {}
            }
          }
          talos.sv.symbol.formal_argument @a <{direction = 3 : i32, hierarchical_name = "top.f.a", is_const, name = "a", node_id = 8 : i64, semantic_type = !q}> {}
          talos.sv.symbol.variable @result <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 9 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.n", referenced_symbol = @root::@i::@body::@n, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "top.f", referenced_symbol = @root::@i::@body::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !q}> {
                  talos.sv.expression.member_access <{node_id = 15 : i64, referenced_path = "top.C::q", referenced_symbol = @root::@i::@body::@C::@q, semantic_type = !bank}> attributes {member_name = "q"} {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.o", referenced_symbol = @root::@i::@body::@o, semantic_type = !obj}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
