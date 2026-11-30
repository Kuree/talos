// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 10.4.2: a nonblocking assignment to a selection of a class
// property updates only the selected bits when it commits. Each update carries
// its value and a mask of the bits it covers, positioned in the property or,
// below an unpacked-array element, in that element's reference path.
//
// class C;
//   bit [7:0] b;
//   struct { bit [3:0] a; real r; } u;
//   bit [3:0] m [4];
// endclass
// module top;
//   C c = new;
//   int i;
//   initial begin
//     c.b[i] <= 1'b0;
//     c.u.a[1] <= 1'b0;
//     c.m[i][0] <= 1'b0;
//   end
// endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[B:.*]] = simulation.class.field_ref %{{.*}}[@__talos_class_s3_C_field_0]
// CHECK: %[[INDEX:.*]] = arith.extsi
// CHECK: %[[BV:.*]] = simulation.bits.dyn_insert %false into %c0_i8 at %[[INDEX]]
// CHECK: %[[BM:.*]] = simulation.bits.dyn_insert %true into %c0_i8 at %[[INDEX]]
// CHECK: %[[BVALUE:.*]] = simulation.packed.unflatten %[[BV]]
// CHECK: %[[BMASK:.*]] = simulation.packed.unflatten %[[BM]]
// CHECK: simulation.managed.nba.enqueue_masked %[[BVALUE]] to %[[B]] mask %[[BMASK]] :
// CHECK: %[[U:.*]] = simulation.class.field_ref %{{.*}}[@__talos_class_s3_C_field_1]
// CHECK: %[[ZERO:.*]] = simulation.packed.unflatten %c0_i4
// CHECK: %[[AV:.*]] = simulation.aggregate.insert %false into %[[ZERO]][2]
// CHECK: %[[AM:.*]] = simulation.aggregate.insert %true into %[[ZERO]][2]
// CHECK: %[[UZERO:.*]] = simulation.aggregate.construct %[[ZERO]], %cst
// CHECK: %[[UV:.*]] = simulation.aggregate.insert %[[AV]] into %[[UZERO]][0]
// CHECK: %[[UM:.*]] = simulation.aggregate.insert %[[AM]] into %[[UZERO]][0]
// CHECK: simulation.managed.nba.enqueue_masked %[[UV]] to %[[U]] mask %[[UM]] :
// CHECK: %[[MV:.*]] = simulation.aggregate.insert %false into %[[ZERO]][3]
// CHECK: %[[MM:.*]] = simulation.aggregate.insert %true into %[[ZERO]][3]
// CHECK: %[[ELEMENT:.*]] = simulation.reference_path.aggregate_element
// CHECK: simulation.managed.nba.enqueue_masked %[[MV]] to %[[ELEMENT]] mask %[[MM]] :
// CHECK-NOT: simulation.managed.load
// CHECK: simulation.return

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 92 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s27.this}> {
        talos.sv.symbol.class_property @s4.b <{hierarchical_name = "C::b", name = "b", node_id = 4 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.class_property @s5.u <{hierarchical_name = "C::u", name = "u", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"C", false, false, false, false, false, false, 0, 68, 68, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {
        }
        talos.sv.symbol.class_property @s6.m <{hierarchical_name = "C::m", name = "m", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {
        }
        talos.sv.symbol.subroutine @s7.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 14 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 15 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 16 : i64}> {
          }
          talos.sv.symbol.formal_argument @s12.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 17 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s13.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s15.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 23 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s17.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 24 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 25 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 26 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.type.unpacked_struct_type @s24 <{hierarchical_name = "C", node_id = 59 : i64, semantic_type = !talos.source_aggregate<"C", false, false, false, false, false, false, 0, 68, 68, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {
          talos.sv.symbol.field @s25.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "C.a", name = "a", node_id = 60 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
          }
          talos.sv.symbol.field @s26.r <{bit_offset = 4 : i64, field_index = 1 : i64, hierarchical_name = "C.r", name = "r", node_id = 61 : i64, semantic_type = !talos.real}> {
          }
        }
        talos.sv.symbol.variable @s27.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 62 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s19.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 27 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s20.top <{hierarchical_name = "top", name = "top", node_id = 28 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s21.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.variable @s22.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 32 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 33 : i64}> {
            talos.sv.statement.list <{node_id = 34 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 36 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 37 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 38 : i64, referenced_path = "C::b", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false, member_name = "b"} {
                      talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s22.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 41 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 43 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 45 : i64, referenced_path = "C.a", referenced_symbol = @s1.$root::@s2::@s3.C::@s24::@s25.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                      talos.sv.expression.member_access <{node_id = 46 : i64, referenced_path = "C::u", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.u, semantic_type = !talos.source_aggregate<"C", false, false, false, false, false, false, 0, 68, 68, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, member_name = "u"} {
                        talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                        }
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 49 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 51 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 52 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 54 : i64, referenced_path = "C::m", referenced_symbol = @s1.$root::@s2::@s3.C::@s6.m, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "m"} {
                        talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s22.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 58 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
