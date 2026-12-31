// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

// IEEE 1800-2023 7.3.2, 8.4, 9.4.3, 13.5.2: watching a tagged unpacked union
// from a class property, ref argument, or module variable extracts each
// container member with union.extract (or ref.subelement) and watches its
// container_size across narrow/wide (2-state and 4-state), nested, struct,
// unpacked array, and direct-member forms.

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!q = !talos.queue<!int, 0>
!d = !talos.dynarray<!talos.ranged_packed_array<136 : 0 x !logic>>
!a = !talos.assoc<!int, !talos.ranged_packed_array<78 : 0 x !bit>, false>
!s = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 32, 32, 0, [
  {name = "sq", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q}]>
!us = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "Q", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q}]>
!uw = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "E", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void},
  {name = "L", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<135 : 0 x !logic>},
  {name = "Q", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q},
  {name = "D", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !d},
  {name = "A", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !a},
  {name = "S", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !s},
  {name = "U", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !q>}]>
!un = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "K", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int},
  {name = "In", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !us}]>
!C = !talos.class_handle<@r::@cu::@C>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !C, this_variable_symbol = @r::@cu::@C::@th}> {
        talos.sv.symbol.class_property @us <{hierarchical_name = "C::us", name = "us", node_id = 4 : i64, semantic_type = !us}> {}
        talos.sv.symbol.class_property @uw <{hierarchical_name = "C::uw", name = "uw", node_id = 5 : i64, semantic_type = !uw}> {}
        talos.sv.symbol.class_property @un <{hierarchical_name = "C::un", name = "un", node_id = 6 : i64, semantic_type = !un}> {}
        talos.sv.symbol.variable @th <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 7 : i64, semantic_type = !C}> {}
      }
      talos.sv.type.unpacked_union_type @ut <{hierarchical_name = "$unit", node_id = 8 : i64, semantic_type = !uw}> {
        talos.sv.symbol.field @Q <{bit_offset = 0 : i64, field_index = 2 : i64, hierarchical_name = ".Q", name = "Q", node_id = 9 : i64, semantic_type = !q}> {}
      }
    }
    talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 10 : i64, referenced_path = "t", referenced_symbol = @dt}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 11 : i64}> {
        talos.sv.symbol.variable @c <{hierarchical_name = "t.c", lifetime = 1 : i32, name = "c", node_id = 12 : i64, semantic_type = !C}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, name = "v", node_id = 13 : i64, semantic_type = !uw}> {}
        talos.sv.symbol.variable @fl <{hierarchical_name = "t.fl", lifetime = 1 : i32, name = "fl", node_id = 14 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @f4 <{hierarchical_name = "t.f4", name = "f4", node_id = 15 : i64, return_variable_symbol = @r::@t::@b::@f4::@fr, semantic_type = !talos.subroutine<(!us, !uw, !un, !q) -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 16 : i64}> { talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.fl", referenced_symbol = @r::@t::@b::@fl, semantic_type = !int}> {} }
          talos.sv.symbol.formal_argument @a0 <{direction = 0 : i32, hierarchical_name = "t.f4.a0", name = "a0", node_id = 18 : i64, semantic_type = !us}> {}
          talos.sv.symbol.formal_argument @a1 <{direction = 0 : i32, hierarchical_name = "t.f4.a1", name = "a1", node_id = 19 : i64, semantic_type = !uw}> {}
          talos.sv.symbol.formal_argument @a2 <{direction = 0 : i32, hierarchical_name = "t.f4.a2", name = "a2", node_id = 20 : i64, semantic_type = !un}> {}
          talos.sv.symbol.formal_argument @a3 <{direction = 0 : i32, hierarchical_name = "t.f4.a3", name = "a3", node_id = 21 : i64, semantic_type = !q}> {}
          talos.sv.symbol.variable @fr <{hierarchical_name = "t.f4.f4", is_compiler_generated, name = "f4", node_id = 22 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @fw <{hierarchical_name = "t.fw", name = "fw", node_id = 23 : i64, return_variable_symbol = @r::@t::@b::@fw::@fr, semantic_type = !talos.subroutine<(!uw) -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 24 : i64}> { talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.fl", referenced_symbol = @r::@t::@b::@fl, semantic_type = !int}> {} }
          talos.sv.symbol.formal_argument @a0 <{direction = 0 : i32, hierarchical_name = "t.fw.a0", name = "a0", node_id = 26 : i64, semantic_type = !uw}> {}
          talos.sv.symbol.variable @fr <{hierarchical_name = "t.fw.fw", is_compiler_generated, name = "fw", node_id = 27 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @fq <{hierarchical_name = "t.fq", name = "fq", node_id = 28 : i64, return_variable_symbol = @r::@t::@b::@fq::@fr, semantic_type = !talos.subroutine<(!q) -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 29 : i64}> { talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "t.fl", referenced_symbol = @r::@t::@b::@fl, semantic_type = !int}> {} }
          talos.sv.symbol.formal_argument @a0 <{direction = 0 : i32, hierarchical_name = "t.fq.a0", name = "a0", node_id = 31 : i64, semantic_type = !q}> {}
          talos.sv.symbol.variable @fr <{hierarchical_name = "t.fq.fq", is_compiler_generated, name = "fq", node_id = 32 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @wr <{hierarchical_name = "t.wr", name = "wr", node_id = 33 : i64, semantic_type = !talos.subroutine<(!uw) -> (), true>, subroutine_kind = 1 : i32}> {
          talos.sv.statement.list <{node_id = 34 : i64}> {
            talos.sv.statement.wait <{node_id = 35 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fw", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_symbol = @r::@t::@b::@fw, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.wr.r", referenced_symbol = @r::@t::@b::@wr::@ra, semantic_type = !uw}> {}
              }
              talos.sv.statement.empty <{node_id = 38 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 39 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fq", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_symbol = @r::@t::@b::@fq, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 41 : i64, referenced_path = ".Q", referenced_symbol = @r::@cu::@ut::@Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, member_name = "Q"} {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.wr.r", referenced_symbol = @r::@t::@b::@wr::@ra, semantic_type = !uw}> {}
                }
              }
              talos.sv.statement.empty <{node_id = 43 : i64}> {}
            }
          }
          talos.sv.symbol.formal_argument @ra <{direction = 3 : i32, hierarchical_name = "t.wr.r", name = "r", node_id = 44 : i64, semantic_type = !uw}> {}
        }
        talos.sv.symbol.procedural_block @pb <{hierarchical_name = "t", node_id = 45 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 46 : i64}> {
            talos.sv.statement.wait <{node_id = 47 : i64}> {
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "f4", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 48 : i64, referenced_symbol = @r::@t::@b::@f4, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 49 : i64, referenced_path = "C::us", referenced_symbol = @r::@cu::@C::@us, semantic_type = !us}> attributes {field_ordinal = 0 : i64, member_name = "us"} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !C}> {}
                }
                talos.sv.expression.member_access <{node_id = 51 : i64, referenced_path = "C::uw", referenced_symbol = @r::@cu::@C::@uw, semantic_type = !uw}> attributes {field_ordinal = 1 : i64, member_name = "uw"} {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !C}> {}
                }
                talos.sv.expression.member_access <{node_id = 53 : i64, referenced_path = "C::un", referenced_symbol = @r::@cu::@C::@un, semantic_type = !un}> attributes {field_ordinal = 2 : i64, member_name = "un"} {
                  talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !C}> {}
                }
                talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = ".Q", referenced_symbol = @r::@cu::@ut::@Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, member_name = "Q"} {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !uw}> {}
                }
              }
              talos.sv.statement.empty <{node_id = 57 : i64}> {}
            }
            talos.sv.statement.wait <{node_id = 58 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fq", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 59 : i64, referenced_symbol = @r::@t::@b::@fq, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 60 : i64, referenced_path = ".Q", referenced_symbol = @r::@cu::@ut::@Q, semantic_type = !q}> attributes {field_ordinal = 2 : i64, member_name = "Q"} {
                  talos.sv.expression.member_access <{node_id = 61 : i64, referenced_path = "C::uw", referenced_symbol = @r::@cu::@C::@uw, semantic_type = !uw}> attributes {field_ordinal = 1 : i64, member_name = "uw"} {
                    talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !C}> {}
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 63 : i64}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 64 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "wr", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 65 : i64, referenced_symbol = @r::@t::@b::@wr, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !uw}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 67 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "wr", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 68 : i64, referenced_symbol = @r::@t::@b::@wr, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.member_access <{node_id = 69 : i64, referenced_path = "C::uw", referenced_symbol = @r::@cu::@C::@uw, semantic_type = !uw}> attributes {field_ordinal = 1 : i64, member_name = "uw"} {
                  talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !C}> {}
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
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.union.extract %{{.+}}[2]
// CHECK: simulation.managed.watch container_size
