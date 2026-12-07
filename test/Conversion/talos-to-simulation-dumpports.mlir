// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// This fixture also pins Slang's validated compatibility extension: a bare
// filename and multiple module selections in one call.

module {
  talos.sv.symbol.definition @s0.leaf <{
    definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.definition @s1.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 1 : i64
  }> {
  }
  talos.sv.symbol.root @s2.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64
  }> {
    talos.sv.symbol.compilation_unit @s3 <{
      hierarchical_name = "$unit", node_id = 3 : i64
    }> {
    }
    talos.sv.symbol.instance @s4.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 4 : i64, referenced_path = "top",
      referenced_symbol = @s1.top
    }> {
      talos.sv.symbol.instance_body @s5.top <{
        hierarchical_name = "top", name = "top", node_id = 5 : i64
      }> {
        talos.sv.symbol.instance @s6.a <{
          hierarchical_name = "top.a", is_uninstantiated = false, name = "a",
          node_id = 6 : i64, referenced_path = "leaf",
          referenced_symbol = @s0.leaf
        }> {
          talos.sv.symbol.instance_body @s7.leaf <{
            hierarchical_name = "top.a", name = "leaf", node_id = 7 : i64
          }> {
          }
        }
        talos.sv.symbol.instance @s8.b <{
          hierarchical_name = "top.b", is_uninstantiated = false, name = "b",
          node_id = 8 : i64, referenced_path = "leaf",
          referenced_symbol = @s0.leaf
        }> {
          talos.sv.symbol.instance_body @s9.leaf <{
            hierarchical_name = "top.b", name = "leaf", node_id = 9 : i64
          }> {
          }
        }
        talos.sv.symbol.procedural_block @s10 <{
          hierarchical_name = "top", node_id = 10 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 12 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
            }
          }
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 14 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.empty_argument <{
                node_id = 15 : i64, semantic_type = !talos.void
              }> {
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 17 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.conversion <{
                node_id = 18 : i64, semantic_type = !talos.string
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "default.evcd", node_id = 19 : i64,
                  semantic_type = !talos.ranged_packed_array<95 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.call <{
              argument_count = 2 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 21 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.empty_argument <{
                node_id = 22 : i64, semantic_type = !talos.void
              }> {
              }
              talos.sv.expression.conversion <{
                node_id = 23 : i64, semantic_type = !talos.string
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "omitted.evcd", node_id = 24 : i64,
                  semantic_type = !talos.ranged_packed_array<95 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
            talos.sv.expression.call <{
              argument_count = 2 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 26 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.arbitrary_symbol <{
                node_id = 27 : i64, referenced_path = "top.a",
                referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.a,
                semantic_type = !talos.void
              }> {
              }
              talos.sv.expression.arbitrary_symbol <{
                node_id = 28 : i64, referenced_path = "top.b",
                referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.b,
                semantic_type = !talos.void
              }> {
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
            talos.sv.expression.call <{
              argument_count = 3 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 30 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.arbitrary_symbol <{
                node_id = 31 : i64, referenced_path = "top.a",
                referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.a,
                semantic_type = !talos.void
              }> {
              }
              talos.sv.expression.arbitrary_symbol <{
                node_id = 32 : i64, referenced_path = "top.b",
                referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.b,
                semantic_type = !talos.void
              }> {
              }
              talos.sv.expression.conversion <{
                node_id = 33 : i64, semantic_type = !talos.string
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "multi.evcd", node_id = 34 : i64,
                  semantic_type = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "$dumpportsoff",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 36 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
            }
          }
          talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "$dumpportson",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 38 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.conversion <{
                node_id = 39 : i64, semantic_type = !talos.string
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "named.evcd", node_id = 40 : i64,
                  semantic_type = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.call <{
              argument_count = 2 : i64, callee_name = "$dumpportslimit",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false,
              has_this_class = false, is_super_class = false,
              is_system_call = true, node_id = 42 : i64,
              semantic_type = !talos.void, subroutine_kind = 1 : i32,
              system_library_cell = "work.top", system_scope_path = "top",
              system_scope_symbol = @s2.$root::@s4.top::@s5.top
            }> {
              talos.sv.expression.integer_literal <{
                constant_value = "64", node_id = 43 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {
              }
              talos.sv.expression.conversion <{
                node_id = 44 : i64, semantic_type = !talos.string
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "named.evcd", node_id = 45 : i64,
                  semantic_type = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[DEFAULT0:.*]] = simulation.string.literal "dumpports.vcd"
// CHECK: %[[TOP0:.*]] = simulation.string.literal "top"
// CHECK: simulation.dump.ports {{.*}}, %[[DEFAULT0]], %{{.*}}, %[[TOP0]] :
// CHECK: %[[DEFAULT1:.*]] = simulation.string.literal "dumpports.vcd"
// CHECK: %[[TOP1:.*]] = simulation.string.literal "top"
// CHECK: simulation.dump.ports {{.*}}, %[[DEFAULT1]], %{{.*}}, %[[TOP1]] :
// CHECK: %[[NAMED0:.*]] = simulation.string.literal "default.evcd"
// CHECK: %[[TOP2:.*]] = simulation.string.literal "top"
// CHECK: simulation.dump.ports {{.*}}, %[[NAMED0]], %{{.*}}, %[[TOP2]] :
// CHECK: %[[NAMED1:.*]] = simulation.string.literal "omitted.evcd"
// CHECK: %[[TOP3:.*]] = simulation.string.literal "top"
// CHECK: simulation.dump.ports {{.*}}, %[[NAMED1]], %{{.*}}, %[[TOP3]] :
// One call is one op that carries all of its scopes.
// CHECK: %[[DEFAULT2:.*]] = simulation.string.literal "dumpports.vcd"
// CHECK: %[[A0:.*]] = simulation.string.literal "top.a"
// CHECK: %[[B0:.*]] = simulation.string.literal "top.b"
// CHECK: simulation.dump.ports {{.*}}, %[[DEFAULT2]], %{{.*}}, %[[A0]], %[[B0]] :
// CHECK: %[[NAMED2:.*]] = simulation.string.literal "multi.evcd"
// CHECK: %[[A1:.*]] = simulation.string.literal "top.a"
// CHECK: %[[B1:.*]] = simulation.string.literal "top.b"
// CHECK: simulation.dump.ports {{.*}}, %[[NAMED2]], %{{.*}}, %[[A1]], %[[B1]] :
// CHECK: %[[ALL:.*]] = simulation.string.literal ""
// CHECK: simulation.dump.ports_control {{.*}}, %[[ALL]], {{.*}} <{action = 0 : i32}>
// CHECK: %[[CONTROL:.*]] = simulation.string.literal "named.evcd"
// CHECK: simulation.dump.ports_control {{.*}}, %[[CONTROL]], {{.*}} <{action = 1 : i32}>
// CHECK: %[[LIMIT_PATH:.*]] = simulation.string.literal "named.evcd"
// CHECK: simulation.dump.ports_control {{.*}}, %[[LIMIT_PATH]], {{.*}} <{action = 4 : i32}>
