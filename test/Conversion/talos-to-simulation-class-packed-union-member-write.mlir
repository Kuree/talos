// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Every member of a packed union holds the union's low bits (IEEE 1800-2023
// 7.3.1). A write to a member of a packed union held in a class property reads
// the union, rewrites those bits and stores the union back, instead of failing
// the lowering without a diagnostic:
//
//   typedef struct packed {logic a; logic [2:0] b;} s;
//   typedef union packed {logic [3:0] w; s v;} u;
//   class C; u m; endclass
//   C obj = new;
//   initial obj.m.v.b = 3'd5;

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[FIELD:.+]] = simulation.class.field_ref %{{.+}}[@__talos_class_s7_C_field_0]
// CHECK: %[[OLD:.+]] = simulation.managed.load %[[FIELD]]
// CHECK: %[[BITS:.+]] = simulation.packed.flatten %[[OLD]]
// CHECK: %[[V:.+]] = simulation.packed.unflatten %[[BITS]] : (!simulation.logic<4>) -> !simulation.packed_struct
// CHECK: %[[NEW:.+]] = simulation.aggregate.insert %{{.+}} into %[[V]][1]
// CHECK: %[[NEWBITS:.+]] = simulation.packed.flatten %[[NEW]]
// CHECK: %[[UNION:.+]] = simulation.packed.unflatten %[[NEWBITS]] : (!simulation.logic<4>) -> !simulation.packed_union
// CHECK: simulation.managed.store %[[UNION]] to %[[FIELD]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s7.C <{bitstream_width = 4 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 7 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s7.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s7.C::@s23.this}> {
          talos.sv.symbol.class_property @s8.m <{hierarchical_name = "top.C::m", name = "m", node_id = 8 : i64, semantic_type = !talos.source_aggregate<"top", true, true, false, false, true, false, 4, 4, 4, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "v", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}]>}> {
          }
          talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 10 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 12 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 15 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 17 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 18 : i64}> {
            }
            talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 19 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 20 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 21 : i64}> {
            }
            talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 22 : i64, semantic_type = !int}> {
            }
          }
          talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 24 : i64}> {
            }
            talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 25 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 26 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 27 : i64}> {
            }
            talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 28 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s23.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 40 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s7.C>}> {
          }
        }
        talos.sv.symbol.variable @s21.obj <{hierarchical_name = "top.obj", lifetime = 1 : i32, name = "obj", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s7.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s7.C>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 31 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s24::@s26.b, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                talos.sv.expression.member_access <{node_id = 35 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27::@s29.v, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "v", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "top.C::m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.C::@s8.m, semantic_type = !talos.source_aggregate<"top", true, true, false, false, true, false, 4, 4, 4, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "v", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}]>}> attributes {is_signed = false, member_name = "m"} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.obj", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.obj, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s7.C>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.expression.conversion <{node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "3'b101", is_implicit = true, is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "3'b101", node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.type.packed_struct_type @s24 <{hierarchical_name = "top", node_id = 41 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
          talos.sv.symbol.field @s25.a <{bit_offset = 3 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 42 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.field @s26.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 43 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
        talos.sv.type.packed_union_type @s27 <{hierarchical_name = "top", node_id = 44 : i64, semantic_type = !talos.source_aggregate<"top", true, true, false, false, true, false, 4, 4, 4, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "v", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}]>}> {
          talos.sv.symbol.field @s28.w <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.w", name = "w", node_id = 45 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
          talos.sv.symbol.field @s29.v <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.v", name = "v", node_id = 46 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 3 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
          }
        }
      }
    }
  }
}

