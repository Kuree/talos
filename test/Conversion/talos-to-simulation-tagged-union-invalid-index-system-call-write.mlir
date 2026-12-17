// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.4.5: a write through an invalid array index writes
// nothing, so it cannot select an inactive tagged union member (11.9). The
// destination of $cast, the key an associative array traversal method
// writes, the outputs of $countdrivers and $q_full, and the memory of
// $readmemh are write targets: their member check passes when the index
// names no storage.
//
// typedef struct { int x; int y; } s_t;
// typedef union tagged { int i; s_t s; } pair_t;
// typedef union tagged { logic [7:0] mem[3]; int k; } um_t;
// module top;
//   pair_t up[2];
//   um_t um[2];
//   logic [3:0] jx;
//   int r, src;
//   int aa[int];
//   wire w;
//   initial r = $cast(up[jx].s.x, src);
//   initial r = aa.first(up[jx].s.x);
//   initial r = $countdrivers(w, up[jx].s.x);
//   initial r = $q_full(1, up[jx].s.x);
//   initial $readmemh("m.hex", um[jx].mem);
// endmodule

!t12 = !talos.integral<1, false, false, 0 : 0, bit>
!t11 = !talos.integral<1, false, true, 0 : 0, logic>
!t10 = !talos.integral<32, true, false, 31 : 0, int>
!t9 = !talos.ranged_packed_array<39 : 0 x !t12>
!t8 = !talos.ranged_packed_array<31 : 0 x !t12>
!t7 = !talos.ranged_packed_array<3 : 0 x !t11>
!t6 = !talos.assoc<!t10, !t10, false>
!t5 = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<7 : 0 x !t11>>
!t4 = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t10}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t10}]>
!t3 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "mem", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t5}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t10}]>
!t2 = !talos.ranged_unpacked_array<0 : 1 x !t3>
!t1 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t10}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t4}]>
!t0 = !talos.ranged_unpacked_array<0 : 1 x !t1>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.s_t <{hierarchical_name = "s_t", name = "s_t", node_id = 3 : i64, semantic_type = !t4}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
      }
      talos.sv.type.type_alias @s4.pair_t <{hierarchical_name = "pair_t", name = "pair_t", node_id = 4 : i64, semantic_type = !t1}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
      }
      talos.sv.type.type_alias @s5.um_t <{hierarchical_name = "um_t", name = "um_t", node_id = 5 : i64, semantic_type = !t3}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.um_t], path = array<i64>}]} {
      }
      talos.sv.type.unpacked_union_type @s20 <{hierarchical_name = "$unit", node_id = 77 : i64, semantic_type = !t3}> {
        talos.sv.symbol.field @s21.mem <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".mem", name = "mem", node_id = 78 : i64, semantic_type = !t5}> {
        }
        talos.sv.symbol.field @s22.k <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".k", name = "k", node_id = 79 : i64, semantic_type = !t10}> {
        }
      }
      talos.sv.type.unpacked_union_type @s23 <{hierarchical_name = "$unit", node_id = 80 : i64, semantic_type = !t1}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
        talos.sv.symbol.field @s24.i <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".i", name = "i", node_id = 81 : i64, semantic_type = !t10}> {
        }
        talos.sv.symbol.field @s25.s <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".s", name = "s", node_id = 82 : i64, semantic_type = !t4}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
        }
      }
      talos.sv.type.unpacked_struct_type @s26 <{hierarchical_name = "$unit", node_id = 83 : i64, semantic_type = !t4}> {
        talos.sv.symbol.field @s27.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".x", name = "x", node_id = 84 : i64, semantic_type = !t10}> {
        }
        talos.sv.symbol.field @s28.y <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = ".y", name = "y", node_id = 85 : i64, semantic_type = !t10}> {
        }
      }
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 6 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "top", name = "top", node_id = 7 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s8.up <{hierarchical_name = "top.up", lifetime = 1 : i32, name = "up", node_id = 8 : i64, semantic_type = !t0}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
        }
        talos.sv.symbol.variable @s9.um <{hierarchical_name = "top.um", lifetime = 1 : i32, name = "um", node_id = 9 : i64, semantic_type = !t2}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.um_t], path = array<i64: 0>}]} {
        }
        talos.sv.symbol.variable @s10.jx <{hierarchical_name = "top.jx", lifetime = 1 : i32, name = "jx", node_id = 10 : i64, semantic_type = !t7}> {
        }
        talos.sv.symbol.variable @s11.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 11 : i64, semantic_type = !t10}> {
        }
        talos.sv.symbol.variable @s12.src <{hierarchical_name = "top.src", lifetime = 1 : i32, name = "src", node_id = 12 : i64, semantic_type = !t10}> {
        }
        talos.sv.symbol.variable @s13.aa <{hierarchical_name = "top.aa", lifetime = 1 : i32, name = "aa", node_id = 13 : i64, semantic_type = !t6}> {
        }
        talos.sv.symbol.net @s14.w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !t11}> {
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !t10}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s11.r, semantic_type = !t10}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$cast", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, dynamic_cast_kind = 0 : i32, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !t10, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = true} {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 21 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s26::@s27.x, semantic_type = !t10}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 22 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s23::@s25.s, semantic_type = !t4}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                      talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                        talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.up, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                        }
                        talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.jx, semantic_type = !t7}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                  talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.src", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s12.src, semantic_type = !t10}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 28 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !t10}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s11.r, semantic_type = !t10}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "first", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 32 : i64, semantic_type = !t10, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.aa", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s13.aa, semantic_type = !t6}> attributes {is_signed = false} {
                }
                talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s26::@s27.x, semantic_type = !t10}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 35 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s23::@s25.s, semantic_type = !t4}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                    talos.sv.expression.element_select <{node_id = 36 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                      talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.up, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                      }
                      talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.jx, semantic_type = !t7}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 39 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !t10}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s11.r, semantic_type = !t10}> attributes {is_signed = true} {
              }
              talos.sv.expression.conversion <{node_id = 43 : i64, semantic_type = !t10}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.conversion <{node_id = 44 : i64, semantic_type = !t8}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$countdrivers", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !t12, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s14.w, semantic_type = !t11}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                      talos.sv.expression.member_access <{node_id = 48 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s26::@s27.x, semantic_type = !t10}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                        talos.sv.expression.member_access <{node_id = 49 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s23::@s25.s, semantic_type = !t4}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                          talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                            talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.up, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                            }
                            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.jx, semantic_type = !t7}> attributes {is_signed = false} {
                            }
                          }
                        }
                      }
                      talos.sv.expression.empty_argument <{node_id = 53 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 54 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !t10}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s11.r, semantic_type = !t10}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$q_full", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 58 : i64, semantic_type = !t10, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 59 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 60 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 61 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s26::@s27.x, semantic_type = !t10}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 62 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s23::@s25.s, semantic_type = !t4}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                      talos.sv.expression.element_select <{node_id = 63 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                        talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.up, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                        }
                        talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.jx, semantic_type = !t7}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                  talos.sv.expression.empty_argument <{node_id = 66 : i64, semantic_type = !t10}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s19 <{hierarchical_name = "top", node_id = 67 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 69 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "m.hex", node_id = 70 : i64, semantic_type = !t9}> attributes {is_signed = false} {
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !t5}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 72 : i64, referenced_path = ".mem", referenced_symbol = @s1.$root::@s2::@s20::@s21.mem, semantic_type = !t5}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "mem", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !t3}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.um_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.um", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s9.um, semantic_type = !t2}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.um_t], path = array<i64: 0>}]} {
                    }
                    talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.jx, semantic_type = !t7}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 76 : i64, semantic_type = !t5}> attributes {is_signed = false} {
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
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal
