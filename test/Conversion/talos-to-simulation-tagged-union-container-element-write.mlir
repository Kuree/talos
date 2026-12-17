// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.4.5, 7.8.6, 7.10.1: a write through a dynamic array index
// outside [0, size), a queue index outside [0, size] (a write at size
// appends), an associative array key with x or z bits, or an invalid index
// of a fixed array reached by a ref formal writes nothing, so it cannot
// select an inactive tagged union member (11.9). The member check of such a
// write passes when the element is not storage, here for writes by an
// output argument and by a method's ref formal.
//
// typedef struct { int x; int y; } s_t;
// typedef union tagged { int i; s_t s; } pair_t;
// typedef pair_t arr_t[2];
// class C;
//   task tw(ref arr_t a, input logic [3:0] j); a[j].s.x = 7; endtask
// endclass
// module top;
//   pair_t q[$];
//   pair_t d[];
//   pair_t aa[logic [3:0]];
//   arr_t f;
//   logic [3:0] jx;
//   function automatic void fout(output int a); a = 7; endfunction
//   initial fout(q[jx].s.x);
//   initial fout(d[jx].s.x);
//   initial fout(aa[jx].s.x);
//   C c;
//   initial c.tw(f, jx);
// endmodule

!t16 = !talos.class_handle<@s1.$root::@s2::@s6.C>
!t15 = !talos.subroutine<() -> !talos.void, false>
!t14 = !talos.integral<1, false, false, 0 : 0, bit>
!t13 = !talos.subroutine<() -> !talos.string, false>
!t12 = !talos.integral<32, true, false, 31 : 0, int>
!t11 = !talos.subroutine<(!talos.string) -> !talos.void, false>
!t10 = !talos.subroutine<() -> !t12, false>
!t9 = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!t8 = !talos.subroutine<(!t14) -> !talos.void, false>
!t7 = !talos.subroutine<(!t12) -> !talos.void, false>
!t6 = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t12}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t12}]>
!t5 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t12}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t6}]>
!t4 = !talos.dynarray<!t5>
!t3 = !talos.queue<!t5, 0>
!t2 = !talos.ranged_unpacked_array<0 : 1 x !t5>
!t1 = !talos.assoc<!t9, !t5, false>
!t0 = !talos.subroutine<(!t2, !t9) -> (), true>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.s_t <{hierarchical_name = "s_t", name = "s_t", node_id = 3 : i64, semantic_type = !t6}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
      }
      talos.sv.type.type_alias @s4.pair_t <{hierarchical_name = "pair_t", name = "pair_t", node_id = 4 : i64, semantic_type = !t5}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
      }
      talos.sv.type.type_alias @s5.arr_t <{hierarchical_name = "arr_t", name = "arr_t", node_id = 5 : i64, semantic_type = !t2}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.arr_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
      }
      talos.sv.type.class_type @s6.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 6 : i64, semantic_type = !t16, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s6.C::@s43.this}> {
        talos.sv.symbol.subroutine @s7.tw <{hierarchical_name = "C::tw", name = "tw", node_id = 7 : i64, semantic_type = !t0, subroutine_kind = 1 : i32, this_variable_path = "C::tw.this", this_variable_symbol = @s1.$root::@s2::@s6.C::@s7.tw::@s10.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !t12}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s40::@s41.x, semantic_type = !t12}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                talos.sv.expression.member_access <{node_id = 11 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s37::@s39.s, semantic_type = !t6}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                  talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !t5}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "C::tw.a", referenced_symbol = @s1.$root::@s2::@s6.C::@s7.tw::@s8.a, semantic_type = !t2}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.arr_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                    }
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "C::tw.j", referenced_symbol = @s1.$root::@s2::@s6.C::@s7.tw::@s9.j, semantic_type = !t9}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !t12}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s8.a <{direction = 3 : i32, hierarchical_name = "C::tw.a", name = "a", node_id = 16 : i64, semantic_type = !t2}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.arr_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
          }
          talos.sv.symbol.formal_argument @s9.j <{direction = 0 : i32, hierarchical_name = "C::tw.j", name = "j", node_id = 17 : i64, semantic_type = !t9}> {
          }
          talos.sv.symbol.variable @s10.this <{hierarchical_name = "C::tw.this", is_compiler_generated, is_const, name = "this", node_id = 18 : i64, semantic_type = !t16}> {
          }
        }
        talos.sv.symbol.subroutine @s11.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 19 : i64, semantic_type = !t10, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 21 : i64, semantic_type = !t15, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s13.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 23 : i64, semantic_type = !t15, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 24 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s14.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 25 : i64, semantic_type = !t13, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 26 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s15.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 27 : i64, semantic_type = !t11, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 28 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 29 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s17.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 30 : i64, semantic_type = !t7, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 32 : i64, semantic_type = !t12}> {
          }
        }
        talos.sv.symbol.subroutine @s19.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 33 : i64, semantic_type = !t8, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 34 : i64}> {
          }
          talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 35 : i64, semantic_type = !t14}> {
          }
        }
        talos.sv.symbol.subroutine @s21.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 36 : i64, semantic_type = !t8, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 37 : i64}> {
          }
          talos.sv.symbol.formal_argument @s22.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 38 : i64, semantic_type = !t14}> {
          }
        }
        talos.sv.symbol.variable @s43.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 95 : i64, semantic_type = !t16}> {
        }
      }
      talos.sv.type.unpacked_union_type @s37 <{hierarchical_name = "$unit", node_id = 89 : i64, semantic_type = !t5}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
        talos.sv.symbol.field @s38.i <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".i", name = "i", node_id = 90 : i64, semantic_type = !t12}> {
        }
        talos.sv.symbol.field @s39.s <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".s", name = "s", node_id = 91 : i64, semantic_type = !t6}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
        }
      }
      talos.sv.type.unpacked_struct_type @s40 <{hierarchical_name = "$unit", node_id = 92 : i64, semantic_type = !t6}> {
        talos.sv.symbol.field @s41.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".x", name = "x", node_id = 93 : i64, semantic_type = !t12}> {
        }
        talos.sv.symbol.field @s42.y <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = ".y", name = "y", node_id = 94 : i64, semantic_type = !t12}> {
        }
      }
    }
    talos.sv.symbol.instance @s23.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 39 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s24.top <{hierarchical_name = "top", name = "top", node_id = 40 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s25.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 41 : i64, semantic_type = !t3}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
        }
        talos.sv.symbol.variable @s26.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 42 : i64, semantic_type = !t4}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
        }
        talos.sv.symbol.variable @s27.aa <{hierarchical_name = "top.aa", lifetime = 1 : i32, name = "aa", node_id = 43 : i64, semantic_type = !t1}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 1>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1, 1>}]} {
        }
        talos.sv.symbol.variable @s28.f <{hierarchical_name = "top.f", lifetime = 1 : i32, name = "f", node_id = 44 : i64, semantic_type = !t2}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.arr_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
        }
        talos.sv.symbol.variable @s29.jx <{hierarchical_name = "top.jx", lifetime = 1 : i32, name = "jx", node_id = 45 : i64, semantic_type = !t9}> {
        }
        talos.sv.symbol.subroutine @s30.fout <{hierarchical_name = "top.fout", name = "fout", node_id = 46 : i64, semantic_type = !t7, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 47 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, semantic_type = !t12}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.fout.a", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s30.fout::@s31.a, semantic_type = !t12}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 50 : i64, semantic_type = !t12}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s31.a <{direction = 1 : i32, hierarchical_name = "top.fout.a", name = "a", node_id = 51 : i64, semantic_type = !t12}> {
          }
        }
        talos.sv.symbol.procedural_block @s32 <{hierarchical_name = "top", node_id = 52 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fout", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 54 : i64, referenced_path = "top.fout", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s30.fout, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 56 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s40::@s41.x, semantic_type = !t12}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 57 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s37::@s39.s, semantic_type = !t6}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                    talos.sv.expression.element_select <{node_id = 58 : i64, semantic_type = !t5}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                      talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s25.q, semantic_type = !t3}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                      }
                      talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s29.jx, semantic_type = !t9}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 61 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s33 <{hierarchical_name = "top", node_id = 62 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fout", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 64 : i64, referenced_path = "top.fout", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s30.fout, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 66 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s40::@s41.x, semantic_type = !t12}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 67 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s37::@s39.s, semantic_type = !t6}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                    talos.sv.expression.element_select <{node_id = 68 : i64, semantic_type = !t5}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                      talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s26.d, semantic_type = !t4}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                      }
                      talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s29.jx, semantic_type = !t9}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 71 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s34 <{hierarchical_name = "top", node_id = 72 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 73 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fout", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 74 : i64, referenced_path = "top.fout", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s30.fout, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 76 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s40::@s41.x, semantic_type = !t12}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 77 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s37::@s39.s, semantic_type = !t6}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                    talos.sv.expression.element_select <{node_id = 78 : i64, semantic_type = !t5}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                      talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.aa", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s27.aa, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 1>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1, 1>}]} {
                      }
                      talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s29.jx, semantic_type = !t9}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 81 : i64, semantic_type = !t12}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s35.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 82 : i64, semantic_type = !t16}> {
        }
        talos.sv.symbol.procedural_block @s36 <{hierarchical_name = "top", node_id = 83 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 84 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "tw", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 85 : i64, referenced_path = "C::tw", referenced_symbol = @s1.$root::@s2::@s6.C::@s7.tw, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s35.c, semantic_type = !t16}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s28.f, semantic_type = !t2}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.arr_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
              }
              talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s23.top::@s24.top::@s29.jx, semantic_type = !t9}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[INDEX:.*]] = arith.select
// CHECK: simulation.reference_path.aggregate_element %{{.*}}, %{{.*}}, %[[INDEX]]
// CHECK: %[[LOW:.*]] = arith.cmpi sge, %[[INDEX]], %{{.*}} : i64
// CHECK: %[[HIGH:.*]] = arith.cmpi sle, %[[INDEX]], %{{.*}} : i64
// CHECK: %[[VALID:.*]] = arith.andi %[[LOW]], %[[HIGH]] : i1
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.reference_path.index %{{.*}}, %[[QUEUE:.*]][%[[POSITION:.*]]] watching
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[QUEUE]]
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.cmpi ugt, %[[POSITION]], %[[SIZE]] : i64
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.reference_path.index %{{.*}}, %[[ARRAY:.*]][%[[POSITION:.*]]] watching
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[ARRAY]]
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.cmpi uge, %[[POSITION]], %[[SIZE]] : i64
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.reference_path.assoc %{{.*}}, %{{.*}}[%[[KEY:.*]]] watching
// CHECK: %[[BITS:.*]] = simulation.logic.to_bits %[[KEY]]
// CHECK: %[[KNOWN:.*]] = simulation.logic.from_bits %[[BITS]]
// CHECK: %[[VALID:.*]] = simulation.logic.compare case_eq %[[KEY]], %[[KNOWN]]
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal
