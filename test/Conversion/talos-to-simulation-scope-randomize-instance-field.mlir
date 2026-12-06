// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// std::randomize(x) in C::new can target the current object's x
// (lrm-2023.txt:11705–11709,36569–36582).

!object = !talos.class_handle<@root::@unit::@C>
!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @C <{
        bitstream_width = 32 : i64, constructor_path = "C::new",
        constructor_symbol = @root::@unit::@C::@new, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C",
        implemented_interfaces = [], is_abstract = false, is_final = false,
        is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !object
      }> {
        talos.sv.symbol.class_property @x <{hierarchical_name = "C::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @new <{
          hierarchical_name = "C::new", is_constructor, name = "new", node_id = 5 : i64,
          semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32,
          this_variable_path = "C::new.this", this_variable_symbol = @root::@unit::@C::@new::@this
        }> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>,
              has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 7 : i64,
              semantic_type = !int, subroutine_kind = 0 : i32
            }> attributes {is_signed = true} {
              talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
                talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                  talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "C::x", referenced_symbol = @root::@unit::@C::@x, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "21", node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "C::x", referenced_symbol = @root::@unit::@C::@x, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @this <{hierarchical_name = "C::new.this", is_compiler_generated, is_const, name = "this", node_id = 16 : i64, semantic_type = !object}> {}
        }
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 17 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 18 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @obj <{hierarchical_name = "top.obj", lifetime = 1 : i32, name = "obj", node_id = 19 : i64, semantic_type = !object}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 20 : i64, semantic_type = !object}> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64>,
              has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64,
              referenced_path = "C::new", referenced_symbol = @root::@unit::@C::@new,
              semantic_type = !talos.void, subroutine_kind = 0 : i32
            }> {}
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}
// CHECK-SAME: %[[CONTEXT:[a-z0-9]+]]: !simulation.context
// CHECK-SAME: %[[THIS:[a-z0-9]+]]: !simulation.class_handle<@
// CHECK-SAME: simulation.hierarchical_name = "C::new"
// CHECK: %[[X:.*]] = simulation.class.field_ref %[[THIS]][@{{.*}}_field_0]
// CHECK: simulation.random.state %[[CONTEXT]]
// CHECK: simulation.managed.store {{.*}} to %[[X]] : i32,
