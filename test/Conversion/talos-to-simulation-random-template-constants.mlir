// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=UNSAT
// REQUIRES: compiled-sampler

// Two-state mode omits four-state frontend folds on expressions such as wide
// casts and localparam arithmetic, leaving pure constant captures in both the
// constraint-template and legacy random-program lowering paths. Compile-time
// Z3 analysis must evaluate constant captures so it proves unsatisfiability
// and emits the warning across <64, >64, and >128 bits, packed struct/union
// constants, and inline constraints, while staying quiet on satisfiable calls.
// UNSAT: :108:{{[0-9]+}}: warning: these constraints cannot all hold
// UNSAT: :113:{{[0-9]+}}: warning: these constraints cannot all hold
// UNSAT: :118:{{[0-9]+}}: warning: these constraints cannot all hold
// UNSAT: :138:{{[0-9]+}}: warning: these constraints cannot all hold
// UNSAT-NOT: warning: these constraints cannot all hold

!w16 = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>
!w65 = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>
!w130 = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>
!ps130 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 130, 130, 130, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 66 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<65 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}]>
!pu130 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 130, 130, 130, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>
!e16 = !talos.enum<"E16", !w16>
!e65 = !talos.enum<"E65", !w65>
!e130 = !talos.enum<"E130", !w130>
!i1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
module attributes {native.two_state, talos.enum_domains = [{names = ["A16", "B16"], type = !e16, values = ["16'h1", "16'h2"]}, {names = ["A65", "B65"], type = !e65, values = ["65'h1", "65'h2"]}, {names = ["A130", "B130"], type = !e130, values = ["130'h1", "130'h2"]}], llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 3 : i64}> {
      talos.sv.symbol.parameter @HI16 <{constant_value = "16'h8000", hierarchical_name = "HI16", is_local_param, name = "HI16", semantic_type = !w16, node_id = 4 : i64}> {}
      talos.sv.symbol.parameter @HI130 <{constant_value = "130'h200000000000000000000000000000000", hierarchical_name = "HI130", is_local_param, name = "HI130", semantic_type = !w130, node_id = 5 : i64}> {}
      talos.sv.symbol.parameter @PSVAL <{constant_value = "130'h40000000000000001", hierarchical_name = "PSVAL", is_local_param, name = "PSVAL", semantic_type = !ps130, node_id = 6 : i64}> {}
      talos.sv.symbol.parameter @PUVAL <{constant_value = "130'h7", hierarchical_name = "PUVAL", is_local_param, name = "PUVAL", semantic_type = !pu130, node_id = 93 : i64}> {}
      talos.sv.type.class_type @TemplateCast <{bitstream_width = 65 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "TemplateCast", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "TemplateCast", semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, this_variable_path = "TemplateCast::this", this_variable_symbol = @root::@unit::@TemplateCast::@this, node_id = 7 : i64}> {
        talos.sv.symbol.class_property @e65 <{hierarchical_name = "TemplateCast::e65", name = "e65", rand_mode = 1 : i32, semantic_type = !e65, node_id = 8 : i64}> {}
        talos.sv.symbol.constraint_block @c <{hierarchical_name = "TemplateCast::c", name = "c", this_variable_path = "TemplateCast::c.this", this_variable_symbol = @root::@unit::@TemplateCast::@c::@this, node_id = 9 : i64}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 10 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 11 : i64}> {
              talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 12 : i64}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{semantic_type = !w65, node_id = 13 : i64}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{referenced_path = "TemplateCast::e65", referenced_symbol = @root::@unit::@TemplateCast::@e65, semantic_type = !e65, node_id = 14 : i64}> attributes {is_signed = false} {}
                }
                talos.sv.expression.conversion <{semantic_type = !w65, node_id = 15 : i64}> attributes {is_implicit = false, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, semantic_type = !i32, node_id = 16 : i64}> attributes {is_signed = true} {}
                }
              }
            }
          }
          talos.sv.symbol.variable @this <{hierarchical_name = "TemplateCast::c.this", is_compiler_generated, is_const, name = "this", semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, node_id = 17 : i64}> {}
        }
        talos.sv.symbol.variable @this <{hierarchical_name = "TemplateCast::this", is_compiler_generated, is_const, name = "this", semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, node_id = 18 : i64}> {}
      }
      talos.sv.type.class_type @ParamWide <{bitstream_width = 146 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "ParamWide", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "ParamWide", semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, this_variable_path = "ParamWide::this", this_variable_symbol = @root::@unit::@ParamWide::@this, node_id = 19 : i64}> {
        talos.sv.symbol.class_property @e16 <{hierarchical_name = "ParamWide::e16", name = "e16", rand_mode = 1 : i32, semantic_type = !e16, node_id = 20 : i64}> {}
        talos.sv.symbol.class_property @e130 <{hierarchical_name = "ParamWide::e130", name = "e130", rand_mode = 1 : i32, semantic_type = !e130, node_id = 21 : i64}> {}
        talos.sv.symbol.constraint_block @c <{hierarchical_name = "ParamWide::c", name = "c", this_variable_path = "ParamWide::c.this", this_variable_symbol = @root::@unit::@ParamWide::@c::@this, node_id = 22 : i64}> {
          talos.sv.constraint.list <{item_count = 2 : i64, node_id = 23 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 24 : i64}> {
              talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 25 : i64}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{semantic_type = !w16, node_id = 26 : i64}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{referenced_path = "ParamWide::e16", referenced_symbol = @root::@unit::@ParamWide::@e16, semantic_type = !e16, node_id = 27 : i64}> attributes {is_signed = false} {}
                }
                talos.sv.expression.binary_op <{operator_kind = 6 : i32, semantic_type = !w16, node_id = 28 : i64}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{referenced_path = "HI16", referenced_symbol = @root::@unit::@HI16, semantic_type = !w16, node_id = 29 : i64}> attributes {is_signed = false} {}
                  talos.sv.expression.conversion <{semantic_type = !w16, node_id = 30 : i64}> attributes {is_implicit = false, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, semantic_type = !i32, node_id = 31 : i64}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 32 : i64}> {
              talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 33 : i64}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{semantic_type = !w130, node_id = 34 : i64}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{referenced_path = "ParamWide::e130", referenced_symbol = @root::@unit::@ParamWide::@e130, semantic_type = !e130, node_id = 35 : i64}> attributes {is_signed = false} {}
                }
                talos.sv.expression.binary_op <{operator_kind = 6 : i32, semantic_type = !w130, node_id = 36 : i64}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{referenced_path = "HI130", referenced_symbol = @root::@unit::@HI130, semantic_type = !w130, node_id = 37 : i64}> attributes {is_signed = false} {}
                  talos.sv.expression.conversion <{semantic_type = !w130, node_id = 38 : i64}> attributes {is_implicit = false, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, semantic_type = !i32, node_id = 39 : i64}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @this <{hierarchical_name = "ParamWide::c.this", is_compiler_generated, is_const, name = "this", semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, node_id = 40 : i64}> {}
        }
        talos.sv.symbol.variable @this <{hierarchical_name = "ParamWide::this", is_compiler_generated, is_const, name = "this", semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, node_id = 41 : i64}> {}
      }
      talos.sv.type.class_type @Plain <{bitstream_width = 130 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "Plain", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Plain", semantic_type = !talos.class_handle<@root::@unit::@Plain>, this_variable_path = "Plain::this", this_variable_symbol = @root::@unit::@Plain::@this, node_id = 42 : i64}> {
        talos.sv.symbol.class_property @e <{hierarchical_name = "Plain::e", name = "e", rand_mode = 1 : i32, semantic_type = !e130, node_id = 43 : i64}> {}
        talos.sv.symbol.variable @this <{hierarchical_name = "Plain::this", is_compiler_generated, is_const, name = "this", semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 44 : i64}> {}
      }
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", referenced_path = "top", referenced_symbol = @top, node_id = 45 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 46 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @tc <{hierarchical_name = "top.tc", lifetime = 1 : i32, name = "tc", semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, node_id = 47 : i64}> {
          talos.sv.expression.new_class <{is_super_class = false, semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, node_id = 48 : i64}> {}
        }
        talos.sv.symbol.variable @pw <{hierarchical_name = "top.pw", lifetime = 1 : i32, name = "pw", semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, node_id = 49 : i64}> {
          talos.sv.expression.new_class <{is_super_class = false, semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, node_id = 50 : i64}> {}
        }
        talos.sv.symbol.variable @p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 51 : i64}> {
          talos.sv.expression.new_class <{is_super_class = false, semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 52 : i64}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", procedure_kind = 0 : i32, node_id = 53 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 54 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, subroutine_kind = 0 : i32, semantic_type = !i32, system_scope_path = "top", system_scope_symbol = @root::@instance::@body, node_id = 56 : i64}> {
                talos.sv.expression.named_value <{referenced_path = "top.tc", referenced_symbol = @root::@instance::@body::@tc, semantic_type = !talos.class_handle<@root::@unit::@TemplateCast>, node_id = 57 : i64}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, subroutine_kind = 0 : i32, semantic_type = !i32, system_scope_path = "top", system_scope_symbol = @root::@instance::@body, node_id = 59 : i64}> {
                talos.sv.expression.named_value <{referenced_path = "top.pw", referenced_symbol = @root::@instance::@body::@pw, semantic_type = !talos.class_handle<@root::@unit::@ParamWide>, node_id = 60 : i64}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, subroutine_kind = 0 : i32, semantic_type = !i32, system_scope_path = "top", system_scope_symbol = @root::@instance::@body, node_id = 62 : i64}> {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 63 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 64 : i64}> {
                    talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 65 : i64}> attributes {is_signed = false} {
                      talos.sv.expression.conversion <{semantic_type = !w130, node_id = 66 : i64}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.named_value <{referenced_path = "Plain::e", referenced_symbol = @root::@unit::@Plain::@e, semantic_type = !e130, node_id = 67 : i64}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.binary_op <{operator_kind = 6 : i32, semantic_type = !w130, node_id = 68 : i64}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{referenced_path = "HI130", referenced_symbol = @root::@unit::@HI130, semantic_type = !w130, node_id = 69 : i64}> attributes {is_signed = false} {}
                        talos.sv.expression.conversion <{semantic_type = !w130, node_id = 70 : i64}> attributes {is_implicit = false, is_signed = false} {
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, semantic_type = !i32, node_id = 71 : i64}> attributes {is_signed = true} {}
                        }
                      }
                    }
                  }
                }
                talos.sv.expression.named_value <{referenced_path = "top.p", referenced_symbol = @root::@instance::@body::@p, semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 72 : i64}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 73 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, subroutine_kind = 0 : i32, semantic_type = !i32, system_scope_path = "top", system_scope_symbol = @root::@instance::@body, node_id = 74 : i64}> {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 75 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 76 : i64}> {
                    talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 77 : i64}> attributes {is_signed = false} {
                      talos.sv.expression.conversion <{semantic_type = !w130, node_id = 78 : i64}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.named_value <{referenced_path = "Plain::e", referenced_symbol = @root::@unit::@Plain::@e, semantic_type = !e130, node_id = 79 : i64}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.binary_op <{operator_kind = 6 : i32, semantic_type = !w130, node_id = 80 : i64}> attributes {is_signed = false} {
                        talos.sv.expression.conversion <{semantic_type = !w130, node_id = 94 : i64}> attributes {is_implicit = true, is_signed = false} {
                          talos.sv.expression.named_value <{referenced_path = "PSVAL", referenced_symbol = @root::@unit::@PSVAL, semantic_type = !ps130, node_id = 81 : i64}> attributes {is_signed = false} {}
                        }
                        talos.sv.expression.conversion <{semantic_type = !w130, node_id = 95 : i64}> attributes {is_implicit = true, is_signed = false} {
                          talos.sv.expression.named_value <{referenced_path = "PUVAL", referenced_symbol = @root::@unit::@PUVAL, semantic_type = !pu130, node_id = 96 : i64}> attributes {is_signed = false} {}
                        }
                      }
                    }
                  }
                }
                talos.sv.expression.named_value <{referenced_path = "top.p", referenced_symbol = @root::@instance::@body::@p, semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 82 : i64}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 83 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, subroutine_kind = 0 : i32, semantic_type = !i32, system_scope_path = "top", system_scope_symbol = @root::@instance::@body, node_id = 84 : i64}> {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 85 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 86 : i64}> {
                    talos.sv.expression.binary_op <{operator_kind = 9 : i32, semantic_type = !i1, node_id = 87 : i64}> attributes {is_signed = false} {
                      talos.sv.expression.conversion <{semantic_type = !w130, node_id = 88 : i64}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.named_value <{referenced_path = "Plain::e", referenced_symbol = @root::@unit::@Plain::@e, semantic_type = !e130, node_id = 89 : i64}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.conversion <{semantic_type = !w130, node_id = 90 : i64}> attributes {is_implicit = false, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, semantic_type = !i32, node_id = 91 : i64}> attributes {is_signed = true} {}
                      }
                    }
                  }
                }
                talos.sv.expression.named_value <{referenced_path = "top.p", referenced_symbol = @root::@instance::@body::@p, semantic_type = !talos.class_handle<@root::@unit::@Plain>, node_id = 92 : i64}> {}
              }
            }
          }
        }
      }
    }
  }
}
