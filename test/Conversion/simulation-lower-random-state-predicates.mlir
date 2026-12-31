// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' 2>&1 | FileCheck %s --implicit-check-not=warning:

// IEEE 1800-2023 18.6.1. The predicates over one state variable in a
// constraint contradict each other, for each kind of predicate and each type.
// Several calls with one location share a warning, which needs a proof for all.
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!bits = !talos.ranged_packed_array<3 : 0 x !bit>
!wide = !talos.ranged_packed_array<129 : 0 x !logic>
!widebits = !talos.ranged_packed_array<129 : 0 x !bit>
!enum = !talos.enum<"top.e", !bits>
!struct = !talos.source_aggregate<"top", true, false, false, false, false, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bits}]>
!s_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!s_bits = !simulation.packed_array<3 : 0 x i1>
!s_wide = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
!s_widebits = !simulation.packed_array<129 : 0 x i1>
!s_struct = !simulation.packed_struct<[#simulation.field<name = "a", type = !s_bits, ordinal = 0, packedOffset = 0>]>

// CHECK: state.sv:1:9: warning: these constraints cannot all hold
// CHECK: state.sv:2:9: warning: these constraints cannot all hold
// CHECK: state.sv:3:9: warning: these constraints cannot all hold
// CHECK: state.sv:4:9: warning: these constraints cannot all hold
// CHECK: state.sv:5:9: warning: these constraints cannot all hold
// CHECK: state.sv:6:9: warning: these constraints cannot all hold
// CHECK: state.sv:7:9: warning: these constraints cannot all hold
// CHECK: state.sv:8:9: warning: these constraints cannot all hold
// CHECK: state.sv:9:9: warning: these constraints cannot all hold
// CHECK: state.sv:10:9: warning: these constraints cannot all hold
// CHECK: state.sv:11:9: warning: these constraints cannot all hold
// CHECK: state.sv:15:9: warning: these constraints cannot all hold
// CHECK: simulation.design
simulation.design @predicates {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "equal_int.v"
  simulation.storage.decl 1 in 0 : !s_bits design hierarchy "not_equal_bits.v"
  simulation.storage.decl 2 in 0 : !s_nibble design hierarchy "less_logic.v"
  simulation.storage.decl 3 in 0 : !s_bits design hierarchy "at_most_enum.v"
  simulation.storage.decl 4 in 0 : !s_struct design hierarchy "not_struct.v"
  simulation.storage.decl 5 in 0 : !s_wide design hierarchy "inside_wide_logic.v"
  simulation.storage.decl 6 in 0 : !s_widebits design hierarchy "and_wide_bits.v"
  simulation.storage.decl 7 in 0 : !s_nibble design hierarchy "or_logic.v"
  simulation.storage.decl 8 in 0 : i32 design hierarchy "implies_int.v"
  simulation.storage.decl 9 in 0 : i32 design hierarchy "equivalent_int.v"
  simulation.storage.decl 10 in 0 : i32 design hierarchy "guard_int.v"
  simulation.storage.decl 11 in 0 : i32 design hierarchy "consistent.v"
  simulation.storage.decl 12 in 0 : i32 design hierarchy "one_fails.v"
  simulation.storage.decl 13 in 0 : i32 design hierarchy "one_succeeds.v"
  simulation.storage.decl 14 in 0 : i32 design hierarchy "both_fail_first.v"
  simulation.storage.decl 15 in 0 : i32 design hierarchy "both_fail_second.v"
  simulation.code_unit.decl 1 in 0 initial hierarchy "equal_int"
  simulation.code_unit.decl 2 in 0 initial hierarchy "not_equal_bits"
  simulation.code_unit.decl 3 in 0 initial hierarchy "less_logic"
  simulation.code_unit.decl 4 in 0 initial hierarchy "at_most_enum"
  simulation.code_unit.decl 5 in 0 initial hierarchy "not_struct"
  simulation.code_unit.decl 6 in 0 initial hierarchy "inside_wide_logic"
  simulation.code_unit.decl 7 in 0 initial hierarchy "and_wide_bits"
  simulation.code_unit.decl 8 in 0 initial hierarchy "or_logic"
  simulation.code_unit.decl 9 in 0 initial hierarchy "implies_int"
  simulation.code_unit.decl 10 in 0 initial hierarchy "equivalent_int"
  simulation.code_unit.decl 11 in 0 initial hierarchy "guard_int"
  simulation.code_unit.decl 12 in 0 initial hierarchy "consistent"
  simulation.code_unit.decl 13 in 0 initial hierarchy "one_fails"
  simulation.code_unit.decl 14 in 0 initial hierarchy "one_succeeds"
  simulation.code_unit.decl 15 in 0 initial hierarchy "both_fail_first"
  simulation.code_unit.decl 16 in 0 initial hierarchy "both_fail_second"

  // v == 1; v == 2;
  simulation.func private @equal_int(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 12 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 18 : i64}> {
            talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 16 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":1:9)
    }
    simulation.return
  }

  // v != 1; v == 1;
  simulation.func private @not_equal_bits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 22 : i64}> {
            talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 10 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !bits}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 20 : i64, semantic_type = !bits}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 26 : i64}> {
            talos.sv.expression.binary_op <{node_id = 25 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !bits}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 24 : i64, semantic_type = !bits}> {}
            }
          }
        }
      } loc("state.sv":2:9)
    }
    simulation.return
  }

  // v < 4; v > 4;
  simulation.func private @less_logic(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
      <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 30 : i64}> {
            talos.sv.expression.binary_op <{node_id = 29 : i64, operator_kind = 16 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd4", node_id = 28 : i64, semantic_type = !nibble}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 34 : i64}> {
            talos.sv.expression.binary_op <{node_id = 33 : i64, operator_kind = 14 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd4", node_id = 32 : i64, semantic_type = !nibble}> {}
            }
          }
        }
      } loc("state.sv":3:9)
    }
    simulation.return
  }

  // v <= 1; v >= 2;
  simulation.func private @at_most_enum(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
      <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 38 : i64}> {
            talos.sv.expression.binary_op <{node_id = 37 : i64, operator_kind = 15 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !enum}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 36 : i64, semantic_type = !enum}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 42 : i64}> {
            talos.sv.expression.binary_op <{node_id = 41 : i64, operator_kind = 13 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !enum}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd2", node_id = 40 : i64, semantic_type = !enum}> {}
            }
          }
        }
      } loc("state.sv":4:9)
    }
    simulation.return
  }

  // v == 1; !(v == 1);
  simulation.func private @not_struct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_struct> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
      <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 47 : i64}> {
            talos.sv.expression.binary_op <{node_id = 46 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.conversion <{node_id = 44 : i64, semantic_type = !bits}> {
                talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !struct}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 45 : i64, semantic_type = !bits}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 53 : i64}> {
            talos.sv.expression.unary_op <{node_id = 52 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.binary_op <{node_id = 51 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.conversion <{node_id = 49 : i64, semantic_type = !bits}> {
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !struct}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 50 : i64, semantic_type = !bits}> {}
              }
            }
          }
        }
      } loc("state.sv":5:9)
    }
    simulation.return
  }

  // v inside {1, [4:5]}; v == 2;
  simulation.func private @inside_wide_logic(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_wide> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
      <{code_unit_id = 6 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 60 : i64}> {
            talos.sv.expression.inside <{item_count = 2 : i64, node_id = 59 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !wide}> {}
              talos.sv.expression.integer_literal <{constant_value = "130'd1", node_id = 55 : i64, semantic_type = !wide}> {}
              talos.sv.expression.value_range <{node_id = 58 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> {
                talos.sv.expression.integer_literal <{constant_value = "130'd4", node_id = 56 : i64, semantic_type = !wide}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd5", node_id = 57 : i64, semantic_type = !wide}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 64 : i64}> {
            talos.sv.expression.binary_op <{node_id = 63 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !wide}> {}
              talos.sv.expression.integer_literal <{constant_value = "130'd2", node_id = 62 : i64, semantic_type = !wide}> {}
            }
          }
        }
      } loc("state.sv":6:9)
    }
    simulation.return
  }

  // v == 1 && v == 2;
  simulation.func private @and_wide_bits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_widebits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64})
      <{code_unit_id = 7 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 72 : i64}> {
            talos.sv.expression.binary_op <{node_id = 71 : i64, operator_kind = 19 : i32, semantic_type = !bit}> {
              talos.sv.expression.binary_op <{node_id = 67 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !widebits}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd1", node_id = 66 : i64, semantic_type = !widebits}> {}
              }
              talos.sv.expression.binary_op <{node_id = 70 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !widebits}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd2", node_id = 69 : i64, semantic_type = !widebits}> {}
              }
            }
          }
        }
      } loc("state.sv":7:9)
    }
    simulation.return
  }

  // v == 1 || v == 3; v == 2;
  simulation.func private @or_logic(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
      <{code_unit_id = 8 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 80 : i64}> {
            talos.sv.expression.binary_op <{node_id = 79 : i64, operator_kind = 20 : i32, semantic_type = !logic}> {
              talos.sv.expression.binary_op <{node_id = 75 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 74 : i64, semantic_type = !nibble}> {}
              }
              talos.sv.expression.binary_op <{node_id = 78 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd3", node_id = 77 : i64, semantic_type = !nibble}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 84 : i64}> {
            talos.sv.expression.binary_op <{node_id = 83 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd2", node_id = 82 : i64, semantic_type = !nibble}> {}
            }
          }
        }
      } loc("state.sv":8:9)
    }
    simulation.return
  }

  // (v == 1) -> (v == 2) as an expression; v == 1;
  simulation.func private @implies_int(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64})
      <{code_unit_id = 9 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 92 : i64}> {
            talos.sv.expression.binary_op <{node_id = 91 : i64, operator_kind = 21 : i32, semantic_type = !bit}> {
              talos.sv.expression.binary_op <{node_id = 87 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 86 : i64, semantic_type = !int}> {}
              }
              talos.sv.expression.binary_op <{node_id = 90 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 89 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 96 : i64}> {
            talos.sv.expression.binary_op <{node_id = 95 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 94 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":9:9)
    }
    simulation.return
  }

  // (v == 1) <-> (v == 2); v == 1;
  simulation.func private @equivalent_int(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64})
      <{code_unit_id = 10 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 104 : i64}> {
            talos.sv.expression.binary_op <{node_id = 103 : i64, operator_kind = 22 : i32, semantic_type = !bit}> {
              talos.sv.expression.binary_op <{node_id = 99 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 98 : i64, semantic_type = !int}> {}
              }
              talos.sv.expression.binary_op <{node_id = 102 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 101 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 108 : i64}> {
            talos.sv.expression.binary_op <{node_id = 107 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 106 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":10:9)
    }
    simulation.return
  }

  // v == 1 -> { v == 2; } v == 1;
  simulation.func private @guard_int(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64})
      <{code_unit_id = 11 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.implication <{node_id = 115 : i64}> {
            talos.sv.expression.binary_op <{node_id = 111 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 110 : i64, semantic_type = !int}> {}
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 116 : i64}> {
              talos.sv.expression.binary_op <{node_id = 114 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 113 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 120 : i64}> {
            talos.sv.expression.binary_op <{node_id = 119 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 118 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":11:9)
    }
    simulation.return
  }

  // v < 4; v < 5;
  simulation.func private @consistent(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64})
      <{code_unit_id = 12 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 124 : i64}> {
            talos.sv.expression.binary_op <{node_id = 123 : i64, operator_kind = 16 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "4", node_id = 122 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 128 : i64}> {
            talos.sv.expression.binary_op <{node_id = 127 : i64, operator_kind = 16 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "5", node_id = 126 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":12:9)
    }
    simulation.return
  }

  // Fails for this call, but not for the next one at the same location.
  simulation.func private @one_fails(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64})
      <{code_unit_id = 13 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 132 : i64}> {
            talos.sv.expression.binary_op <{node_id = 131 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 130 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 136 : i64}> {
            talos.sv.expression.binary_op <{node_id = 135 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 133 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 134 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":13:9)
    }
    simulation.return
  }

  simulation.func private @one_succeeds(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64})
      <{code_unit_id = 14 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 140 : i64}> {
            talos.sv.expression.binary_op <{node_id = 139 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 138 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 144 : i64}> {
            talos.sv.expression.binary_op <{node_id = 143 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 142 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":13:9)
    }
    simulation.return
  }

  // Both calls at this location fail.
  simulation.func private @both_fail_first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 14 : i64})
      <{code_unit_id = 15 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 148 : i64}> {
            talos.sv.expression.binary_op <{node_id = 147 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 145 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 146 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 152 : i64}> {
            talos.sv.expression.binary_op <{node_id = 151 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 150 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":15:9)
    }
    simulation.return
  }

  simulation.func private @both_fail_second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 15 : i64})
      <{code_unit_id = 16 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 156 : i64}> {
            talos.sv.expression.binary_op <{node_id = 155 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 154 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 160 : i64}> {
            talos.sv.expression.binary_op <{node_id = 159 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 157 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "3", node_id = 158 : i64, semantic_type = !int}> {}
            }
          }
        }
      } loc("state.sv":15:9)
    }
    simulation.return
  }
}
