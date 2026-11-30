// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2017 11.11 and 18.5: a min:typ:max expression in a dynamic
// constraint contributes only its compilation-selected branch to the random
// constraint template.

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 1 : i64}> {
      talos.sv.type.class_type @class <{bitstream_width = 128 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 2 : i64, semantic_type = !talos.class_handle<@root::@unit::@class>}> {
        talos.sv.symbol.class_property @value <{hierarchical_name = "C::value", name = "value", node_id = 3 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @min_value <{hierarchical_name = "C::min_value", name = "min_value", node_id = 4 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @typ_value <{hierarchical_name = "C::typ_value", name = "typ_value", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @max_value <{hierarchical_name = "C::max_value", name = "max_value", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.constraint_block @selected <{hierarchical_name = "C::selected", name = "selected", node_id = 7 : i64}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
              talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "C::value", referenced_symbol = @root::@unit::@class::@value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.expression.min_typ_max <{node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {selected_index = 1 : i64} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "C::min_value", referenced_symbol = @root::@unit::@class::@min_value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "C::typ_value", referenced_symbol = @root::@unit::@class::@typ_value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "C::max_value", referenced_symbol = @root::@unit::@class::@max_value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.random.constraint_template
// CHECK: %[[VALUE:.*]] = simulation.random.constraint_value 0 : i32
// CHECK-NEXT: %[[TYP:.*]] = simulation.random.constraint_value 1 : i32
// CHECK-NOT: simulation.random.constraint_value 2
// CHECK: %[[EQUAL:.*]] = arith.cmpi eq, %[[VALUE]], %[[TYP]] : i32
// CHECK: simulation.random.hard_constraint %[[EQUAL]]
