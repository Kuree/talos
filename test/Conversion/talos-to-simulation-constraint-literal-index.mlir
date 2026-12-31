// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 6.3.1, 6.11.2, 7.4.5, 11.5.1, 18.5.12. Under --two-state, a literal invalid
// index in a constraint keeps its unknown plane and fails address validation
// (or passes -1 / four-state key for strings and associative arrays) across
// packed/unpacked arrays (<=64, >64, >128), structs, unions, dynamic arrays,
// queues, associative arrays, and strings.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!byte = !talos.integral<8, true, false, 7 : 0, byte>
!int = !talos.integral<32, true, false, 31 : 0, int>
!w4 = !talos.ranged_packed_array<3 : 0 x !bit>
!w64 = !talos.ranged_packed_array<63 : 0 x !bit>
!w65 = !talos.ranged_packed_array<64 : 0 x !bit>
!w129 = !talos.ranged_packed_array<128 : 0 x !bit>
!u2 = !talos.ranged_unpacked_array<0 : 1 x !int>
!ps = !talos.source_aggregate<"PS", true, false, false, false, false, false, 65, 65, 65, 0, [
  {name = "hi", ordinal = 0 : i32, packed_offset = 1 : i64, type = !w64},
  {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}]>
!pu = !talos.source_aggregate<"PU", true, true, false, false, false, false, 129, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w129},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w129}]>
!us = !talos.source_aggregate<"US", false, false, false, false, false, false, 0, 32, 32, 0, [
  {name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int}]>
!psa = !talos.ranged_unpacked_array<0 : 1 x !ps>
!pua = !talos.ranged_unpacked_array<0 : 1 x !pu>
!usa = !talos.ranged_unpacked_array<0 : 1 x !us>
!dyn = !talos.dynarray<!int>
!queue = !talos.queue<!int, 0>
!assoc = !talos.assoc<!int, !int, false>
!str = !talos.string

module attributes {native.two_state} {
  talos.sv.symbol.definition @def_top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.symbol.variable @a <{hierarchical_name = "a", lifetime = 1 : i32, name = "a", node_id = 3 : i64, semantic_type = !u2}> {}
      talos.sv.symbol.variable @p4 <{hierarchical_name = "p4", lifetime = 1 : i32, name = "p4", node_id = 4 : i64, semantic_type = !w4}> {}
      talos.sv.symbol.variable @p65 <{hierarchical_name = "p65", lifetime = 1 : i32, name = "p65", node_id = 5 : i64, semantic_type = !w65}> {}
      talos.sv.symbol.variable @p129 <{hierarchical_name = "p129", lifetime = 1 : i32, name = "p129", node_id = 6 : i64, semantic_type = !w129}> {}
      talos.sv.symbol.variable @psa <{hierarchical_name = "psa", lifetime = 1 : i32, name = "psa", node_id = 7 : i64, semantic_type = !psa}> {}
      talos.sv.symbol.variable @pua <{hierarchical_name = "pua", lifetime = 1 : i32, name = "pua", node_id = 8 : i64, semantic_type = !pua}> {}
      talos.sv.symbol.variable @d <{hierarchical_name = "d", lifetime = 1 : i32, name = "d", node_id = 9 : i64, semantic_type = !dyn}> {}
      talos.sv.symbol.variable @q <{hierarchical_name = "q", lifetime = 1 : i32, name = "q", node_id = 10 : i64, semantic_type = !queue}> {}
      talos.sv.symbol.variable @aa <{hierarchical_name = "aa", lifetime = 1 : i32, name = "aa", node_id = 11 : i64, semantic_type = !assoc}> {}
      talos.sv.symbol.variable @s <{hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 12 : i64, semantic_type = !str}> {}
      talos.sv.symbol.variable @usa <{hierarchical_name = "usa", lifetime = 1 : i32, name = "usa", node_id = 13 : i64, semantic_type = !usa}> {}
      talos.sv.symbol.variable @a2 <{hierarchical_name = "a2", lifetime = 1 : i32, name = "a2", node_id = 14 : i64, semantic_type = !u2}> {}

      talos.sv.type.class_type @C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 20 : i64, semantic_type = !talos.class_handle<@r::@cu::@C>, this_variable_path = "C::this", this_variable_symbol = @r::@cu::@C::@this}> {
        talos.sv.symbol.class_property @t <{hierarchical_name = "C::t", name = "t", node_id = 21 : i64, rand_mode = 1 : i32, semantic_type = !int}> {}
        talos.sv.symbol.variable @this <{hierarchical_name = "C::this", lifetime = 0 : i32, name = "this", node_id = 22 : i64, semantic_type = !talos.class_handle<@r::@cu::@C>}> {}
        talos.sv.symbol.constraint_block @k <{hierarchical_name = "C::k", name = "k", node_id = 23 : i64, this_variable_path = "C::k.this", this_variable_symbol = @r::@cu::@C::@k::@kthis}> {
          talos.sv.constraint.list <{item_count = 9 : i64, node_id = 24 : i64}> {
            // 1. Unpacked array a[4'b0x01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 30 : i64}> {
              talos.sv.expression.binary_op <{node_id = 31 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "a", referenced_symbol = @r::@cu::@a, semantic_type = !u2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 35 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                }
              }
            }
            // 2. Packed <=64 p4[4'b0x01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 36 : i64}> {
              talos.sv.expression.binary_op <{node_id = 37 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.element_select <{node_id = 40 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "p4", referenced_symbol = @r::@cu::@p4, semantic_type = !w4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 42 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
            // 3. Packed >64 p65[65'hz]
            talos.sv.constraint.expression <{is_soft = false, node_id = 43 : i64}> {
              talos.sv.expression.binary_op <{node_id = 44 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "p65", referenced_symbol = @r::@cu::@p65, semantic_type = !w65}> {}
                    talos.sv.expression.integer_literal <{constant_value = "65'b0", node_id = 49 : i64, semantic_type = !w65}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
            // 4. Packed >128 p129[129'hz...1]
            talos.sv.constraint.expression <{is_soft = false, node_id = 50 : i64}> {
              talos.sv.expression.binary_op <{node_id = 51 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "p129", referenced_symbol = @r::@cu::@p129, semantic_type = !w129}> {}
                    talos.sv.expression.integer_literal <{constant_value = "129'b1", node_id = 56 : i64, semantic_type = !w129}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
            // 5. Packed struct array (>64) psa[4'b0x01].lo
            talos.sv.constraint.expression <{is_soft = false, node_id = 57 : i64}> {
              talos.sv.expression.binary_op <{node_id = 58 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.member_access <{node_id = 61 : i64, referenced_path = "lo", referenced_symbol = @r::@cu::@pst::@ps_lo, semantic_type = !bit}> attributes {field_ordinal = 1 : i64, packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 62 : i64, semantic_type = !ps}> {
                      talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "psa", referenced_symbol = @r::@cu::@psa, semantic_type = !psa}> {}
                      talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 64 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                    }
                  }
                }
              }
            }
            // 6. Packed union array (>128) pua[4'b0z01].a[0]
            talos.sv.constraint.expression <{is_soft = false, node_id = 65 : i64}> {
              talos.sv.expression.binary_op <{node_id = 66 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 68 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.element_select <{node_id = 69 : i64, semantic_type = !bit}> {
                    talos.sv.expression.member_access <{node_id = 70 : i64, referenced_path = "a", referenced_symbol = @r::@cu::@put::@pu_a, semantic_type = !w129}> attributes {field_ordinal = 0 : i64, packed_offset = 0 : i64} {
                      talos.sv.expression.element_select <{node_id = 71 : i64, semantic_type = !pu}> {
                        talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "pua", referenced_symbol = @r::@cu::@pua, semantic_type = !pua}> {}
                        talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 73 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 74 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
            // 7. Dynamic array d[4'b0x01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 75 : i64}> {
              talos.sv.expression.binary_op <{node_id = 76 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 78 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "d", referenced_symbol = @r::@cu::@d, semantic_type = !dyn}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 80 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                }
              }
            }
            // 8. Queue q[4'b0z01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 81 : i64}> {
              talos.sv.expression.binary_op <{node_id = 82 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 84 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "q", referenced_symbol = @r::@cu::@q, semantic_type = !queue}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 86 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                }
              }
            }
            // 9. Unpacked struct array usa[4'b0x01].x
            talos.sv.constraint.expression <{is_soft = false, node_id = 103 : i64}> {
              talos.sv.expression.binary_op <{node_id = 104 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "C::t", referenced_symbol = @r::@cu::@C::@t, semantic_type = !int}> {}
                talos.sv.expression.member_access <{node_id = 106 : i64, referenced_path = "x", referenced_symbol = @r::@cu::@ust::@us_x, semantic_type = !int}> attributes {field_ordinal = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 107 : i64, semantic_type = !us}> {
                    talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "usa", referenced_symbol = @r::@cu::@usa, semantic_type = !usa}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 109 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @kthis <{hierarchical_name = "C::k.this", is_compiler_generated, is_const, lifetime = 0 : i32, name = "this", node_id = 25 : i64, semantic_type = !talos.class_handle<@r::@cu::@C>}> {}
        }
        talos.sv.symbol.subroutine @randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 26 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 27 : i64}> {}
        }
        talos.sv.symbol.subroutine @pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 28 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 29 : i64}> {}
        }
        talos.sv.symbol.subroutine @post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 101 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 102 : i64}> {}
        }
      }
      talos.sv.type.class_type @C2 <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C2", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C2", node_id = 200 : i64, semantic_type = !talos.class_handle<@r::@cu::@C2>, this_variable_path = "C2::this", this_variable_symbol = @r::@cu::@C2::@this2}> {
        talos.sv.symbol.class_property @t2 <{hierarchical_name = "C2::t2", name = "t2", node_id = 201 : i64, rand_mode = 1 : i32, semantic_type = !int}> {}
        talos.sv.symbol.variable @this2 <{hierarchical_name = "C2::this", lifetime = 0 : i32, name = "this", node_id = 202 : i64, semantic_type = !talos.class_handle<@r::@cu::@C2>}> {}
        talos.sv.symbol.constraint_block @k2 <{hierarchical_name = "C2::k2", name = "k2", node_id = 203 : i64, this_variable_path = "C2::k2.this", this_variable_symbol = @r::@cu::@C2::@k2::@kthis2}> {
          talos.sv.constraint.list <{item_count = 4 : i64, node_id = 204 : i64}> {
            // 10. Associative array aa[4'b0x01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 87 : i64}> {
              talos.sv.expression.binary_op <{node_id = 88 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "C2::t2", referenced_symbol = @r::@cu::@C2::@t2, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 90 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "aa", referenced_symbol = @r::@cu::@aa, semantic_type = !assoc}> {}
                  talos.sv.expression.conversion <{node_id = 92 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 93 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
            // 11. String s[4'b0x01]
            talos.sv.constraint.expression <{is_soft = false, node_id = 94 : i64}> {
              talos.sv.expression.binary_op <{node_id = 95 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "C2::t2", referenced_symbol = @r::@cu::@C2::@t2, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 97 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.element_select <{node_id = 98 : i64, semantic_type = !byte}> {
                    talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "s", referenced_symbol = @r::@cu::@s, semantic_type = !str}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 100 : i64, semantic_type = !w4}> attributes {constant_invalid_index} {}
                  }
                }
              }
            }
            // 12. Inlined function result in a2[ix()] stays valid two-state 1
            talos.sv.constraint.expression <{is_soft = false, node_id = 130 : i64}> {
              talos.sv.expression.binary_op <{node_id = 131 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 132 : i64, referenced_path = "C2::t2", referenced_symbol = @r::@cu::@C2::@t2, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 133 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "a2", referenced_symbol = @r::@cu::@a2, semantic_type = !u2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 135 : i64, semantic_type = !w4}> attributes {simulation.random_function_expression} {}
                }
              }
            }
            // 13. Inlined function body select p4[1'bz] stays invalid -> 0 (18.5.11)
            talos.sv.constraint.expression <{is_soft = false, node_id = 210 : i64}> {
              talos.sv.expression.binary_op <{node_id = 211 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 212 : i64, referenced_path = "C2::t2", referenced_symbol = @r::@cu::@C2::@t2, semantic_type = !int}> {}
                talos.sv.expression.conversion <{node_id = 213 : i64, semantic_type = !int}> attributes {is_implicit = true, simulation.random_function_expression} {
                  talos.sv.expression.element_select <{node_id = 214 : i64, semantic_type = !bit}> attributes {simulation.random_function_expression} {
                    talos.sv.expression.named_value <{node_id = 215 : i64, referenced_path = "p4", referenced_symbol = @r::@cu::@p4, semantic_type = !w4}> attributes {simulation.random_function_expression} {}
                    talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 216 : i64, semantic_type = !bit}> attributes {constant_invalid_index, simulation.random_function_expression} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @kthis2 <{hierarchical_name = "C2::k2.this", is_compiler_generated, is_const, lifetime = 0 : i32, name = "this", node_id = 205 : i64, semantic_type = !talos.class_handle<@r::@cu::@C2>}> {}
        }
        talos.sv.symbol.subroutine @randomize2 <{hierarchical_name = "C2::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 206 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 207 : i64}> {}
        }
        talos.sv.symbol.subroutine @pre_randomize2 <{hierarchical_name = "C2::pre_randomize", is_builtin, name = "pre_randomize", node_id = 208 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 209 : i64}> {}
        }
        talos.sv.symbol.subroutine @post_randomize2 <{hierarchical_name = "C2::post_randomize", is_builtin, name = "post_randomize", node_id = 217 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.list <{node_id = 218 : i64}> {}
        }
      }
      talos.sv.type.packed_struct_type @pst <{hierarchical_name = "PS", node_id = 110 : i64, semantic_type = !ps}> {
        talos.sv.symbol.field @ps_hi <{bit_offset = 1 : i64, field_index = 0 : i64, hierarchical_name = "PS.hi", name = "hi", node_id = 111 : i64, semantic_type = !w64}> {}
        talos.sv.symbol.field @ps_lo <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "PS.lo", name = "lo", node_id = 112 : i64, semantic_type = !bit}> {}
      }
      talos.sv.type.packed_union_type @put <{hierarchical_name = "PU", node_id = 113 : i64, semantic_type = !pu}> {
        talos.sv.symbol.field @pu_a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "PU.a", name = "a", node_id = 114 : i64, semantic_type = !w129}> {}
        talos.sv.symbol.field @pu_b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "PU.b", name = "b", node_id = 115 : i64, semantic_type = !w129}> {}
      }
      talos.sv.type.unpacked_struct_type @ust <{hierarchical_name = "US", node_id = 116 : i64, semantic_type = !us}> {
        talos.sv.symbol.field @us_x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "US.x", name = "x", node_id = 117 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 120 : i64, referenced_path = "top", referenced_symbol = @def_top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 121 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @obj <{hierarchical_name = "top.obj", lifetime = 1 : i32, name = "obj", node_id = 122 : i64, semantic_type = !talos.class_handle<@r::@cu::@C>}> {}
        talos.sv.symbol.variable @obj2 <{hierarchical_name = "top.obj2", lifetime = 1 : i32, name = "obj2", node_id = 220 : i64, semantic_type = !talos.class_handle<@r::@cu::@C2>}> {}
        talos.sv.symbol.variable @ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 123 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 124 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 221 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 125 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 126 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.ok", referenced_symbol = @r::@top::@body::@ok, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 128 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @r::@top::@body}> {
                  talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.obj", referenced_symbol = @r::@top::@body::@obj, semantic_type = !talos.class_handle<@r::@cu::@C>}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 222 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 223 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 224 : i64, referenced_path = "top.ok", referenced_symbol = @r::@top::@body::@ok, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 225 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @r::@top::@body}> {
                  talos.sv.expression.named_value <{node_id = 226 : i64, referenced_path = "top.obj2", referenced_symbol = @r::@top::@body::@obj2, semantic_type = !talos.class_handle<@r::@cu::@C2>}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// None of the literal-invalid arrays/vectors/structs/unions/dynarrays/queues
// (descriptors 0..7 and 10) is captured or loaded by @unit_0; only aa (8),
// s (9), and the inlined-call array a2 (11) are read.
// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-NOT: simulation.context.storage %arg0[0]
// CHECK-NOT: simulation.context.storage %arg0[1]
// CHECK-NOT: simulation.context.storage %arg0[2]
// CHECK-NOT: simulation.context.storage %arg0[3]
// CHECK-NOT: simulation.context.storage %arg0[4]
// CHECK-NOT: simulation.context.storage %arg0[5]
// CHECK-NOT: simulation.context.storage %arg0[6]
// CHECK-NOT: simulation.context.storage %arg0[7]
// CHECK: simulation.context.storage %arg0[8] : !simulation.ref<!simulation.assoc_array<i32, i32, true, false>>
// CHECK-NEXT: simulation.context.storage %arg0[9] : !simulation.ref<!simulation.string>
// CHECK-NOT: simulation.context.storage %arg0[10]
// CHECK-NEXT: simulation.context.storage %arg0[11] : !simulation.ref<!simulation.unpacked_array<0 : 1 x i32>>
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: simulation.logic.constant 0 : i32, -1 : i32{{.*}} : !simulation.logic<32>
// CHECK-DAG: simulation.assoc.read %{{.+}}, %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> i32
// CHECK-DAG: simulation.string.getc %{{.+}}, %c-1_i64
// CHECK-DAG: simulation.ref.subelement %{{.+}}{{\[\[}}1]] : !simulation.ref<!simulation.unpacked_array<0 : 1 x i32>> -> !simulation.ref<i32>
