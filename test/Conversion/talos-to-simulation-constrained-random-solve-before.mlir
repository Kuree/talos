// RUN: %if z3 %{ talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=SOLVE-BEFORE %}

// `select` has two legal values. After choosing it uniformly, `data` has two
// legal values when select is zero and one when select is one. The generated
// CFG therefore branches on one random bit at the first solve layer and draws
// a second random bit only down the two-row child. The all-enabled path commits
// the selected row directly; masked modes retain the runtime fallback.
// SOLVE-BEFORE-LABEL: simulation.func private @unit_1
// A compile-time solve table is valid only when every property and constraint
// block is enabled. Any partial rand_mode or constraint_mode mask branches to
// the residual ordered solver.
// SOLVE-BEFORE: %[[PROPERTY_MODE_REF:.*]] = simulation.class.field_ref {{.*}}__talos_rand_mode
// SOLVE-BEFORE: %[[CONSTRAINT_MODE_REF:.*]] = simulation.class.field_ref {{.*}}__talos_constraint_mode
// SOLVE-BEFORE: %[[PROPERTY_MODES:.*]] = simulation.managed.load %[[PROPERTY_MODE_REF]]
// SOLVE-BEFORE: %[[CONSTRAINT_MODES:.*]] = simulation.managed.load %[[CONSTRAINT_MODE_REF]]
// SOLVE-BEFORE: %[[RELEVANT_PROPERTY_MODES:.*]] = arith.andi %[[PROPERTY_MODES]], {{.*}} : i64
// SOLVE-BEFORE: %[[ALL_PROPERTIES_ENABLED:.*]] = arith.cmpi eq, %[[RELEVANT_PROPERTY_MODES]], {{.*}} : i64
// SOLVE-BEFORE: %[[RELEVANT_CONSTRAINT_MODES:.*]] = arith.andi %[[CONSTRAINT_MODES]], {{.*}} : i64
// SOLVE-BEFORE: %[[ALL_CONSTRAINTS_ENABLED:.*]] = arith.cmpi eq, %[[RELEVANT_CONSTRAINT_MODES]], {{.*}} : i64
// SOLVE-BEFORE: %[[USE_COMPILE_PLAN:.*]] = arith.andi %[[ALL_CONSTRAINTS_ENABLED]], %[[ALL_PROPERTIES_ENABLED]] : i1
// SOLVE-BEFORE: cf.cond_br %[[USE_COMPILE_PLAN]] weights([1024, 1]), ^[[COMPILE_PLAN:bb[0-9]+]],
// SOLVE-BEFORE: ^[[COMPILE_PLAN]]:
// SOLVE-BEFORE: %[[FIRST_INDEX:.*]] = arith.andi {{.*}}, {{.*}} : i64
// SOLVE-BEFORE: %[[FIRST_ZERO:.*]] = arith.cmpi eq, %[[FIRST_INDEX]], {{.*}} : i64
// SOLVE-BEFORE: cf.cond_br %[[FIRST_ZERO]], ^[[SECOND_DRAW:bb[0-9]+]],
// SOLVE-BEFORE: ^[[SECOND_DRAW]]:
// SOLVE-BEFORE: arith.muli
// SOLVE-BEFORE: %[[SECOND_INDEX:.*]] = arith.andi {{.*}}, {{.*}} : i64
// SOLVE-BEFORE: %[[SECOND_ZERO:.*]] = arith.cmpi eq, %[[SECOND_INDEX]], {{.*}} : i64
// SOLVE-BEFORE: cf.cond_br %[[SECOND_ZERO]]
// SOLVE-BEFORE: simulation.random.solve

module {
  talos.sv.symbol.definition @sb0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 300 : i64}> {
  }
  talos.sv.symbol.root @sb1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 301 : i64}> {
    talos.sv.symbol.compilation_unit @sb2 <{hierarchical_name = "$unit", node_id = 302 : i64}> {
      talos.sv.type.class_type @sb3.C <{bitstream_width = 2 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 303 : i64, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>, this_variable_path = "C::this", this_variable_symbol = @sb1.$root::@sb2::@sb3.C::@sb11.this}> {
        talos.sv.symbol.class_property @sb4.select <{hierarchical_name = "C::select", name = "select", node_id = 304 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.class_property @sb5.data <{hierarchical_name = "C::data", name = "data", node_id = 305 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.constraint_block @sb6.rules <{hierarchical_name = "C::rules", name = "rules", node_id = 306 : i64, this_variable_path = "C::rules.this", this_variable_symbol = @sb1.$root::@sb2::@sb3.C::@sb6.rules::@sb7.this}> {
          talos.sv.constraint.list <{item_count = 2 : i64, node_id = 307 : i64}> {
            talos.sv.constraint.implication <{node_id = 308 : i64}> {
              talos.sv.expression.named_value <{node_id = 309 : i64, referenced_path = "C::select", referenced_symbol = @sb1.$root::@sb2::@sb3.C::@sb4.select, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 310 : i64}> {
                talos.sv.expression.binary_op <{node_id = 311 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.conversion <{node_id = 312 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    talos.sv.expression.named_value <{node_id = 333 : i64, referenced_path = "C::data", referenced_symbol = @sb1.$root::@sb2::@sb3.C::@sb5.data, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 313 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 334 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                }
              }
            }
            talos.sv.constraint.solve_before <{after_count = 1 : i64, node_id = 314 : i64, solve_count = 1 : i64}> {
              talos.sv.expression.named_value <{node_id = 315 : i64, referenced_path = "C::select", referenced_symbol = @sb1.$root::@sb2::@sb3.C::@sb4.select, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
              talos.sv.expression.named_value <{node_id = 316 : i64, referenced_path = "C::data", referenced_symbol = @sb1.$root::@sb2::@sb3.C::@sb5.data, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
            }
          }
          talos.sv.symbol.variable @sb7.this <{hierarchical_name = "C::rules.this", is_compiler_generated, is_const, name = "this", node_id = 317 : i64, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>}> {
          }
        }
        talos.sv.symbol.subroutine @sb8.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 318 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 319 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @sb9.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 320 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 321 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @sb10.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 322 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 323 : i64}> {
          }
        }
        talos.sv.symbol.variable @sb11.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 324 : i64, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @sb12.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 325 : i64, referenced_path = "top", referenced_symbol = @sb0.top}> {
      talos.sv.symbol.instance_body @sb13.top <{hierarchical_name = "top", name = "top", node_id = 326 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @sb14.object <{hierarchical_name = "top.object", lifetime = 1 : i32, name = "object", node_id = 327 : i64, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 328 : i64, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>}> {
          }
        }
        talos.sv.symbol.procedural_block @sb15 <{hierarchical_name = "top", node_id = 329 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 330 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 331 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @sb1.$root::@sb12.top::@sb13.top}> {
              talos.sv.expression.named_value <{node_id = 332 : i64, referenced_path = "top.object", referenced_symbol = @sb1.$root::@sb12.top::@sb13.top::@sb14.object, semantic_type = !talos.class_handle<@sb1.$root::@sb2::@sb3.C>}> {
              }
            }
          }
        }
      }
    }
  }
}
