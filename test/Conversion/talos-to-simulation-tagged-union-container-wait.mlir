// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

// IEEE 1800-2023 7.3.2, 8.4, 9.4.3, 13.5.2: watching a tagged unpacked union
// read from a class property, a ref argument, or a module variable extracts
// each member holding a container with union.extract (or ref.subelement) and
// watches its container_size. Both narrow (<= 128-bit) and wide (> 128-bit,
// 2-state and 4-state) tagged unions, nested unions, structs, unpacked arrays,
// and direct member extracts are covered.

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!q = !talos.queue<!int, 0>
!d = !talos.dynarray<!talos.ranged_packed_array<136 : 0 x !logic>>
!a = !talos.assoc<!int, !talos.ranged_packed_array<78 : 0 x !bit>, false>
!s = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 32, 32, 0, [
  {name = "sq", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q}]>
!u_small = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "Q", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q}]>
!u_wide = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "E", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void},
  {name = "L", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<135 : 0 x !logic>},
  {name = "Q", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q},
  {name = "D", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !d},
  {name = "A", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !a},
  {name = "S", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !s},
  {name = "U", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !q>}]>
!u_nest = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "K", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int},
  {name = "In", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !u_small}]>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{
        bitstream_width = 0 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "C", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>,
        this_variable_path = "C::this",
        this_variable_symbol = @s1.$root::@s2::@s3.C::@s7.this
      }> {
        talos.sv.symbol.class_property @s4.us <{hierarchical_name = "C::us", name = "us", node_id = 4 : i64, semantic_type = !u_small}> {}
        talos.sv.symbol.class_property @s5.uw <{hierarchical_name = "C::uw", name = "uw", node_id = 5 : i64, semantic_type = !u_wide}> {}
        talos.sv.symbol.class_property @s6.un <{hierarchical_name = "C::un", name = "un", node_id = 6 : i64, semantic_type = !u_nest}> {}
        talos.sv.symbol.variable @s7.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 7 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
      }
      talos.sv.type.unpacked_union_type @s8 <{hierarchical_name = "$unit", node_id = 8 : i64, semantic_type = !u_wide}> {
        talos.sv.symbol.field @s9.Q <{bit_offset = 0 : i64, field_index = 2 : i64, hierarchical_name = ".Q", name = "Q", node_id = 9 : i64, semantic_type = !q}> {}
      }
    }
    talos.sv.symbol.instance @s10.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 10 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s11.top <{hierarchical_name = "top", name = "top", node_id = 11 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s12.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 12 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
        talos.sv.symbol.variable @s70.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 70 : i64, semantic_type = !u_wide}> {}
        talos.sv.symbol.variable @s71.flag <{hierarchical_name = "top.flag", lifetime = 1 : i32, name = "flag", node_id = 71 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s13.f_small <{hierarchical_name = "top.f_small", name = "f_small", node_id = 13 : i64, return_variable_path = "top.f_small.f_small", return_variable_symbol = @s1.$root::@s10.top::@s11.top::@s13.f_small::@s15.f_small, semantic_type = !talos.subroutine<(!u_small) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 14 : i64}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s71.flag, semantic_type = !int}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s14.x <{direction = 0 : i32, hierarchical_name = "top.f_small.x", name = "x", node_id = 16 : i64, semantic_type = !u_small}> {}
          talos.sv.symbol.variable @s15.f_small <{hierarchical_name = "top.f_small.f_small", is_compiler_generated, name = "f_small", node_id = 17 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s16.f_wide <{hierarchical_name = "top.f_wide", name = "f_wide", node_id = 18 : i64, return_variable_path = "top.f_wide.f_wide", return_variable_symbol = @s1.$root::@s10.top::@s11.top::@s16.f_wide::@s18.f_wide, semantic_type = !talos.subroutine<(!u_wide) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 19 : i64}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s71.flag, semantic_type = !int}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s17.x <{direction = 0 : i32, hierarchical_name = "top.f_wide.x", name = "x", node_id = 21 : i64, semantic_type = !u_wide}> {}
          talos.sv.symbol.variable @s18.f_wide <{hierarchical_name = "top.f_wide.f_wide", is_compiler_generated, name = "f_wide", node_id = 22 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s19.f_nest <{hierarchical_name = "top.f_nest", name = "f_nest", node_id = 23 : i64, return_variable_path = "top.f_nest.f_nest", return_variable_symbol = @s1.$root::@s10.top::@s11.top::@s19.f_nest::@s21.f_nest, semantic_type = !talos.subroutine<(!u_nest) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 24 : i64}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s71.flag, semantic_type = !int}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s20.x <{direction = 0 : i32, hierarchical_name = "top.f_nest.x", name = "x", node_id = 26 : i64, semantic_type = !u_nest}> {}
          talos.sv.symbol.variable @s21.f_nest <{hierarchical_name = "top.f_nest.f_nest", is_compiler_generated, name = "f_nest", node_id = 27 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s22.f_q <{hierarchical_name = "top.f_q", name = "f_q", node_id = 28 : i64, return_variable_path = "top.f_q.f_q", return_variable_symbol = @s1.$root::@s10.top::@s11.top::@s22.f_q::@s24.f_q, semantic_type = !talos.subroutine<(!q) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 29 : i64}> {
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s71.flag, semantic_type = !int}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s23.x <{direction = 0 : i32, hierarchical_name = "top.f_q.x", name = "x", node_id = 31 : i64, semantic_type = !q}> {}
          talos.sv.symbol.variable @s24.f_q <{hierarchical_name = "top.f_q.f_q", is_compiler_generated, name = "f_q", node_id = 32 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s25.wait_ref <{hierarchical_name = "top.wait_ref", name = "wait_ref", node_id = 33 : i64, semantic_type = !talos.subroutine<(!u_wide) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 34 : i64}> {
            talos.sv.statement.wait <{node_id = 35 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_wide", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_path = "top.f_wide", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s16.f_wide, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.wait_ref.r", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s25.wait_ref::@s26.r, semantic_type = !u_wide}> attributes {is_signed = false} {}
              }
              talos.sv.statement.empty <{node_id = 38 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 39 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_q", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "top.f_q", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s22.f_q, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 41 : i64, referenced_path = ".Q", referenced_symbol = @s1.$root::@s2::@s8::@s9.Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, is_signed = false, member_name = "Q", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.wait_ref.r", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s25.wait_ref::@s26.r, semantic_type = !u_wide}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.empty <{node_id = 43 : i64}> {}
            }
          }
          talos.sv.symbol.formal_argument @s26.r <{direction = 3 : i32, hierarchical_name = "top.wait_ref.r", name = "r", node_id = 44 : i64, semantic_type = !u_wide}> {}
        }
        talos.sv.symbol.procedural_block @s27 <{hierarchical_name = "top", node_id = 45 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 46 : i64}> {
            talos.sv.statement.wait <{node_id = 47 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_small", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 48 : i64, referenced_path = "top.f_small", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s13.f_small, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 49 : i64, referenced_path = "C::us", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.us, semantic_type = !u_small}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "us", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.empty <{node_id = 51 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 52 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_wide", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 53 : i64, referenced_path = "top.f_wide", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s16.f_wide, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 54 : i64, referenced_path = "C::uw", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.uw, semantic_type = !u_wide}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "uw", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.empty <{node_id = 56 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 57 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_nest", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 58 : i64, referenced_path = "top.f_nest", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s19.f_nest, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 59 : i64, referenced_path = "C::un", referenced_symbol = @s1.$root::@s2::@s3.C::@s6.un, semantic_type = !u_nest}> attributes {field_ordinal = 2 : i64, is_signed = false, member_name = "un", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.empty <{node_id = 61 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 62 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_q", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 63 : i64, referenced_path = "top.f_q", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s22.f_q, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 64 : i64, referenced_path = ".Q", referenced_symbol = @s1.$root::@s2::@s8::@s9.Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, is_signed = false, member_name = "Q", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 65 : i64, referenced_path = "C::uw", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.uw, semantic_type = !u_wide}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "uw", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 67 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 72 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f_q", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 73 : i64, referenced_path = "top.f_q", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s22.f_q, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 74 : i64, referenced_path = ".Q", referenced_symbol = @s1.$root::@s2::@s8::@s9.Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, is_signed = false, member_name = "Q", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s70.v, semantic_type = !u_wide}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.empty <{node_id = 76 : i64}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 77 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "wait_ref", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 78 : i64, referenced_path = "top.wait_ref", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s25.wait_ref, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s70.v, semantic_type = !u_wide}> attributes {is_signed = false} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 80 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "wait_ref", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 81 : i64, referenced_path = "top.wait_ref", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s25.wait_ref, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 82 : i64, referenced_path = "C::uw", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.uw, semantic_type = !u_wide}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "uw", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @{{unit_[0-9]+}}({{.*}}!simulation.argument_ref<!simulation.unpacked_union<
// CHECK: simulation.union.extract %{{.+}}[2]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[3]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[4]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[5]
// CHECK: simulation.aggregate.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[6]
// CHECK: simulation.aggregate.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.aggregate.extract %{{.+}}[1]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[2]
// CHECK: simulation.managed.watch container_size

// CHECK-LABEL: simulation.func private @{{unit_[0-9]+}}({{.*}}!simulation.ref<!simulation.class_handle<
// CHECK: simulation.union.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[2]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[3]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[4]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[5]
// CHECK: simulation.aggregate.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[6]
// CHECK: simulation.aggregate.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.aggregate.extract %{{.+}}[1]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[1]
// CHECK: simulation.union.extract %{{.+}}[0]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.ref.subelement %{{.+}}{{\[\[}}2{{\]\]}}
// CHECK: simulation.union.extract %{{.+}}[2]
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.managed.watch container_size
