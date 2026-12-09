// RUN: talos-opt %s --split-input-file --talos-sim-prepare | FileCheck %s
// RUN: talos-opt %s --split-input-file --talos-sim-prepare-inventory | FileCheck %s --check-prefix=INVENTORY

// IEEE 1800-2023 19.4.1: a derived embedded covergroup replaces the instance
// of its base, held by the base's handle. Neither group is constructed here,
// so both groups are pruned and neither handle gets a field.
// CHECK-LABEL: simulation.design
// CHECK-NOT: simulation.covergroup.decl
// CHECK-NOT: debug_name = "g"
// CHECK: simulation.class.decl
// CHECK-NOT: simulation.covergroup.decl
// CHECK-NOT: debug_name = "g"
// The inventory pass deletes both groups and both handles.
// INVENTORY: talos.sv.type.class_type @base
// INVENTORY-NOT: talos.sv.type.covergroup_type
// INVENTORY-NOT: talos.sv.symbol.class_property
// INVENTORY: talos.sv.type.class_type @derived
// INVENTORY-NOT: talos.sv.type.covergroup_type
// INVENTORY-NOT: talos.sv.symbol.class_property

module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.type.class_type @base <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 4 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@base>, this_variable_path = "top.B::this", this_variable_symbol = @root::@instance::@body::@base::@base_this}> {
          talos.sv.type.covergroup_type @base_group <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.B", node_id = 5 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>}> {
            talos.sv.symbol.covergroup_body @base_group_body <{hierarchical_name = "top.B", node_id = 6 : i64, option_count = 0 : i64}> {
            }
          }
          talos.sv.symbol.class_property @base_g <{hierarchical_name = "top.B::g", is_const, name = "g", node_id = 7 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>}> {
          }
          talos.sv.symbol.variable @base_this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 8 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@base>}> {
          }
        }
        talos.sv.type.class_type @derived <{base_class = !talos.class_handle<@root::@instance::@body::@base>, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 9 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@derived>, this_variable_path = "top.D::this", this_variable_symbol = @root::@instance::@body::@derived::@derived_this}> {
          talos.sv.type.covergroup_type @derived_group <{base_group = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>, constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 4 : i32, has_coverage_event = false, hierarchical_name = "top.D", node_id = 10 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
            talos.sv.symbol.covergroup_body @derived_group_body <{hierarchical_name = "top.D", node_id = 11 : i64, option_count = 0 : i64}> {
            }
          }
          talos.sv.symbol.class_property @derived_g <{hierarchical_name = "top.D::g", is_const, name = "g", node_id = 12 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
          }
          talos.sv.symbol.variable @derived_this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 13 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@derived>}> {
          }
        }
      }
    }
  }
}

// -----

// Only the derived group is constructed. Its instance is held by the base's
// handle, so pruning keeps the base group and the handle as well.
// CHECK-LABEL: simulation.design
// CHECK: simulation.covergroup.decl @[[BASE:__talos_covergroup_base_group_[0-9A-F]+]]
// CHECK: simulation.covergroup.decl @{{__talos_covergroup_derived_group_[0-9A-F]+}}
// CHECK-SAME: base @[[BASE]]
// CHECK: simulation.class.field @{{[^ ]+}} of @__talos_class_base at 0 : !simulation.covergroup_handle<@[[BASE]]>
// CHECK-SAME: debug_name = "g"
// CHECK-NOT: simulation.class.field {{.*}} of @__talos_class_derived
// IEEE 1800-2023 19.4.1: the components of the base group also belong to the
// derived one. The inventory pass copies the base's option.weight into the
// derived group, marked as a copy, and keeps the base on a coverage attribute.
// INVENTORY: talos.sv.type.covergroup_type @base_group
// INVENTORY: talos.sv.coverage.option <{{.*}}owner_symbol = @root::@instance::@body::@base::@base_group
// INVENTORY-NOT: coverage.inherited_copy
// INVENTORY: talos.sv.symbol.class_property @base_g
// INVENTORY: talos.sv.type.covergroup_type @derived_group {{.*}}coverage.base_group = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>
// INVENTORY: talos.sv.coverage.option <{{.*}}owner_symbol = @root::@instance::@body::@derived::@derived_group{{.*}}coverage.inherited_copy
// INVENTORY: talos.sv.symbol.class_property @derived_g

module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.type.class_type @base <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 4 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@base>, this_variable_path = "top.B::this", this_variable_symbol = @root::@instance::@body::@base::@base_this}> {
          talos.sv.type.covergroup_type @base_group <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.B", node_id = 5 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>}> {
            talos.sv.symbol.covergroup_body @base_group_body <{hierarchical_name = "top.B", node_id = 6 : i64, option_count = 1 : i64}> {
              talos.sv.coverage.option <{node_id = 21 : i64, option_kind = 1 : i32, owner_kind = 0 : i32, owner_symbol = @root::@instance::@body::@base::@base_group, scope_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
          talos.sv.symbol.class_property @base_g <{hierarchical_name = "top.B::g", is_const, name = "g", node_id = 7 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>}> {
          }
          talos.sv.symbol.variable @base_this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 8 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@base>}> {
          }
        }
        talos.sv.type.class_type @derived <{base_class = !talos.class_handle<@root::@instance::@body::@base>, bitstream_width = 0 : i64, constructor_path = "top.D::new", constructor_symbol = @root::@instance::@body::@derived::@derived_new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 9 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@derived>, this_variable_path = "top.D::this", this_variable_symbol = @root::@instance::@body::@derived::@derived_this}> {
          talos.sv.type.covergroup_type @derived_group <{base_group = !talos.covergroup_handle<@root::@instance::@body::@base::@base_group>, constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 4 : i32, has_coverage_event = false, hierarchical_name = "top.D", node_id = 10 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
            talos.sv.symbol.covergroup_body @derived_group_body <{hierarchical_name = "top.D", node_id = 11 : i64, option_count = 0 : i64}> {
            }
          }
          talos.sv.symbol.class_property @derived_g <{hierarchical_name = "top.D::g", is_const, name = "g", node_id = 12 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
          }
          talos.sv.symbol.subroutine @derived_new <{hierarchical_name = "top.D::new", is_constructor, name = "new", node_id = 14 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.D::new.this", this_variable_symbol = @root::@instance::@body::@derived::@derived_new::@new_this}> {
            talos.sv.statement.list <{node_id = 15 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.D::g", referenced_symbol = @root::@instance::@body::@derived::@derived_g, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
                  }
                  talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 19 : i64, semantic_type = !talos.covergroup_handle<@root::@instance::@body::@derived::@derived_group>}> {
                  }
                }
              }
            }
            talos.sv.symbol.variable @new_this <{hierarchical_name = "top.D::new.this", is_compiler_generated, is_const, name = "this", node_id = 20 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@derived>}> {
            }
          }
          talos.sv.symbol.variable @derived_this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 13 : i64, semantic_type = !talos.class_handle<@root::@instance::@body::@derived>}> {
          }
        }
      }
    }
  }
}
