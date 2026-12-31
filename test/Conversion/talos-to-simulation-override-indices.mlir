// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// The wait follows both indices even when the read itself is skipped.
// The size of a one-element array alone cannot distinguish it from its
// element (4.9.2, 10.6).
// A function with a single eager return can report the field it just read.
// CHECK-LABEL: simulation.func private @top.$override.40(
// CHECK: simulation.observer.reads_begin
// CHECK-NOT: simulation.ref.array_element
// CHECK: simulation.suspend.{{.*}}simulation.reports_managed_reads
// CHECK-LABEL: simulation.func private @top.$override.22(
// CHECK: simulation.ref.subelement
// CHECK: simulation.managed.watch field
// CHECK-LABEL: simulation.func private @top.$override.13(
// CHECK: simulation.ref.array_element
// CHECK: simulation.ref.array_element
// CHECK: simulation.managed.watch field

!int = !talos.integral<32, true, false, 31 : 0, int>
!box = !talos.class_handle<@root::@unit::@box>
!row = !talos.ranged_unpacked_array<0 : 1 x !box>
!grid = !talos.ranged_unpacked_array<0 : 1 x !row>
!one = !talos.ranged_unpacked_array<0 : 0 x !box>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @box <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "Box", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Box", node_id = 3 : i64, semantic_type = !box}> {
        talos.sv.symbol.class_property @x <{hierarchical_name = "Box::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !grid}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !one}> {}
        talos.sv.symbol.variable @i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 9 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 10 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @read <{hierarchical_name = "top.read", name = "read", node_id = 30 : i64, return_variable_path = "top.read.read", return_variable_symbol = @root::@top::@body::@read::@ret, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 31 : i64}> {
            talos.sv.expression.member_access <{node_id = 32 : i64, referenced_path = "Box::x", referenced_symbol = @root::@unit::@box::@x, semantic_type = !int}> attributes {member_name = "x"} {
              talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !box}> {
                talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !row}> {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !grid}> {}
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.i", referenced_symbol = @root::@top::@body::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.i", referenced_symbol = @root::@top::@body::@i, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.read.read", is_compiler_generated, name = "read", node_id = 38 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !int}> {}
                talos.sv.expression.member_access <{node_id = 16 : i64, referenced_path = "Box::x", referenced_symbol = @root::@unit::@box::@x, semantic_type = !int}> attributes {member_name = "x"} {
                  talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !box}> {
                    talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !row}> {
                      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !grid}> {}
                      talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.i", referenced_symbol = @root::@top::@body::@i, semantic_type = !int}> {}
                    }
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.i", referenced_symbol = @root::@top::@body::@i, semantic_type = !int}> {}
                  }
                }
              }
            }
            talos.sv.statement.procedural_assign <{is_force = false, node_id = 22 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !int}> {}
                talos.sv.expression.member_access <{node_id = 25 : i64, referenced_path = "Box::x", referenced_symbol = @root::@unit::@box::@x, semantic_type = !int}> attributes {member_name = "x"} {
                  talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !box}> {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !one}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
            talos.sv.statement.procedural_assign <{is_force = false, node_id = 40 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "read", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_path = "top.read", referenced_symbol = @root::@top::@body::@read, semantic_type = !int, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
      }
    }
  }
}
