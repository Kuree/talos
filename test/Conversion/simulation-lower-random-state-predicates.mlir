// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' 2>&1 | FileCheck %s --implicit-check-not=warning:

// IEEE 1800-2023 18.6.1: contradicting predicates over one state variable warn
// for every predicate kind (==, !=, </>, <=/>=, !, inside, &&, ||, ->, <->,
// implication) and type (int, narrow & >128b bit/logic, enum, packed struct).
// Calls sharing a location warn only when every call at that location is unsat.

!l1 = !talos.integral<1, false, true, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!b4 = !talos.ranged_packed_array<3 : 0 x !b1>
!l130 = !talos.ranged_packed_array<129 : 0 x !l1>
!b130 = !talos.ranged_packed_array<129 : 0 x !b1>
!en = !talos.enum<"t.e", !b4>
!st = !talos.source_aggregate<"t", true, false, false, false, false, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b4}]>
!sl4 = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!sb4 = !simulation.packed_array<3 : 0 x i1>
!sl130 = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
!sb130 = !simulation.packed_array<129 : 0 x i1>
!sst = !simulation.packed_struct<[#simulation.field<name = "a", type = !sb4, ordinal = 0, packedOffset = 0>]>

// CHECK: s:1:1: warning: these constraints cannot all hold
// CHECK: s:2:1: warning: these constraints cannot all hold
// CHECK: s:3:1: warning: these constraints cannot all hold
// CHECK: s:4:1: warning: these constraints cannot all hold
// CHECK: s:5:1: warning: these constraints cannot all hold
// CHECK: s:6:1: warning: these constraints cannot all hold
// CHECK: s:7:1: warning: these constraints cannot all hold
// CHECK: s:10:1: warning: these constraints cannot all hold
// CHECK: simulation.design

simulation.design @predicates {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "vi"
  simulation.storage.decl 1 in 0 : !sb4 design hierarchy "vb"
  simulation.storage.decl 2 in 0 : !sl4 design hierarchy "vn"
  simulation.storage.decl 3 in 0 : !sst design hierarchy "vs"
  simulation.storage.decl 4 in 0 : !sl130 design hierarchy "vw"
  simulation.storage.decl 5 in 0 : !sb130 design hierarchy "vwb"
  simulation.code_unit.decl 1 in 0 initial hierarchy "a"
  simulation.code_unit.decl 2 in 0 initial hierarchy "b"

  simulation.func private @a(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %vi: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
      %vb: !simulation.ref<!sb4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
      %vn: !simulation.ref<!sl4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
      %vs: !simulation.ref<!sst> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
      %vw: !simulation.ref<!sl130> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
      %vwb: !simulation.ref<!sb130> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}>
      attributes {simulation.bindings = [
        #simulation.argument_binding<path = "vi", argument = 1, kind = direct, copyOut = false>,
        #simulation.argument_binding<path = "vb", argument = 2, kind = direct, copyOut = false>,
        #simulation.argument_binding<path = "vn", argument = 3, kind = direct, copyOut = false>,
        #simulation.argument_binding<path = "vs", argument = 4, kind = direct, copyOut = false>,
        #simulation.argument_binding<path = "vw", argument = 5, kind = direct, copyOut = false>,
        #simulation.argument_binding<path = "vwb", argument = 6, kind = direct, copyOut = false>]} {
    // 1: bit[3:0], vb != 1; vb == 1
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 10 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vb", referenced_symbol = @vb, semantic_type = !b4}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 7 : i64, semantic_type = !b4}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vb", referenced_symbol = @vb, semantic_type = !b4}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 11 : i64, semantic_type = !b4}> {}
            }
          }
        }
      } loc("s":1:1)
    }
    // 2: logic[3:0], (vn < 4 || vn > 4); vn == 4
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 20 : i32, semantic_type = !l1}> {
              talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 16 : i32, semantic_type = !l1}> {
                talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "vn", referenced_symbol = @vn, semantic_type = !l4}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd4", node_id = 8 : i64, semantic_type = !l4}> {}
              }
              talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 14 : i32, semantic_type = !l1}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vn", referenced_symbol = @vn, semantic_type = !l4}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd4", node_id = 11 : i64, semantic_type = !l4}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 12 : i64}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "vn", referenced_symbol = @vn, semantic_type = !l4}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd4", node_id = 15 : i64, semantic_type = !l4}> {}
            }
          }
        }
      } loc("s":2:1)
    }
    // 3: enum, vb <= 1; vb >= 2
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 15 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vb", referenced_symbol = @vb, semantic_type = !en}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 7 : i64, semantic_type = !en}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 13 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vb", referenced_symbol = @vb, semantic_type = !en}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd2", node_id = 11 : i64, semantic_type = !en}> {}
            }
          }
        }
      } loc("s":3:1)
    }
    // 4: packed struct, vs == 1; !(vs == 1)
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !b4}> {
                talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "vs", referenced_symbol = @vs, semantic_type = !st}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 8 : i64, semantic_type = !b4}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
            talos.sv.expression.unary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !b4}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "vs", referenced_symbol = @vs, semantic_type = !st}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "4'd1", node_id = 14 : i64, semantic_type = !b4}> {}
              }
            }
          }
        }
      } loc("s":4:1)
    }
    // 5: logic[129:0], vw inside {1, [4:5]}; vw == 2
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 2 : i64, node_id = 5 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vw", referenced_symbol = @vw, semantic_type = !l130}> {}
              talos.sv.expression.integer_literal <{constant_value = "130'd1", node_id = 7 : i64, semantic_type = !l130}> {}
              talos.sv.expression.value_range <{node_id = 8 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> {
                talos.sv.expression.integer_literal <{constant_value = "130'd4", node_id = 9 : i64, semantic_type = !l130}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd5", node_id = 10 : i64, semantic_type = !l130}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 11 : i64}> {
            talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 9 : i32, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "vw", referenced_symbol = @vw, semantic_type = !l130}> {}
              talos.sv.expression.integer_literal <{constant_value = "130'd2", node_id = 14 : i64, semantic_type = !l130}> {}
            }
          }
        }
      } loc("s":5:1)
    }
    // 6: bit[129:0], vwb == 1 && vwb == 2
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 19 : i32, semantic_type = !b1}> {
              talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "vwb", referenced_symbol = @vwb, semantic_type = !b130}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd1", node_id = 8 : i64, semantic_type = !b130}> {}
              }
              talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vwb", referenced_symbol = @vwb, semantic_type = !b130}> {}
                talos.sv.expression.integer_literal <{constant_value = "130'd2", node_id = 11 : i64, semantic_type = !b130}> {}
              }
            }
          }
        }
      } loc("s":6:1)
    }
    // 7: int, guard (vi>=1 -> {vi<=2;}), expr -> ((vi<=2)->(vi==1)), <-> ((vi==1)<->(vi==2))
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 3 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.implication <{node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 13 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i32}> {}
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
              talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 15 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 11 : i64, semantic_type = !i32}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 12 : i64}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 21 : i32, semantic_type = !b1}> {
              talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 15 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 16 : i64, semantic_type = !i32}> {}
              }
              talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 19 : i64, semantic_type = !i32}> {}
              }
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 20 : i64}> {
            talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 22 : i32, semantic_type = !b1}> {
              talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 24 : i64, semantic_type = !i32}> {}
              }
              talos.sv.expression.binary_op <{node_id = 25 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 27 : i64, semantic_type = !i32}> {}
              }
            }
          }
        }
      } loc("s":7:1)
    }
    // 8: consistent (vi < 4; vi < 5) -> no warning
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 16 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "4", node_id = 7 : i64, semantic_type = !i32}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 16 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "5", node_id = 11 : i64, semantic_type = !i32}> {}
            }
          }
        }
      } loc("s":8:1)
    }
    // 9: shared location, fails here but succeeds in @b -> no warning
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i32}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 11 : i64, semantic_type = !i32}> {}
            }
          }
        }
      } loc("s":9:1)
    }
    // 10: shared location, fails here and in @b (also tests int ==) -> one warning
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i32}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 11 : i64, semantic_type = !i32}> {}
            }
          }
        }
      } loc("s":10:1)
    }
    simulation.return
  }

  simulation.func private @b(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %vi: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}>
      attributes {simulation.bindings = [#simulation.argument_binding<path = "vi", argument = 1, kind = direct, copyOut = false>]} {
    // 9: succeeds at shared location
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i32}> {}
            }
          }
        }
      } loc("s":9:1)
    }
    // 10: also fails at shared location
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i32}> {}
            }
          }
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "vi", referenced_symbol = @vi, semantic_type = !i32}> {}
              talos.sv.expression.integer_literal <{constant_value = "3", node_id = 11 : i64, semantic_type = !i32}> {}
            }
          }
        }
      } loc("s":10:1)
    }
    simulation.return
  }
}
