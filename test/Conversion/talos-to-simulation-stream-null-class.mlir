// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.4.14.1: a null class handle is skipped, and any other
// streams its data members. A stream with a class operand therefore has no
// fixed width: it accumulates in the generic bit stream, which is then
// left-aligned and zero-padded into the target (11.4.14).
//
// class C;
//   bit [3:0] data;
// endclass
// module top;
//   C c;
//   bit [7:0] r;
//   initial r = {>>{c, 4'h5}};
// endmodule

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 4 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s22.this}> {
        talos.sv.symbol.class_property @s4.data <{hierarchical_name = "C::data", name = "data", node_id = 4 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.subroutine @s5.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s6.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s7.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 14 : i64}> {
          }
          talos.sv.symbol.formal_argument @s10.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 15 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s11.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 16 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
          talos.sv.symbol.formal_argument @s12.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s13.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 21 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s15.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 23 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 24 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s22.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 37 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s17.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 25 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s18.top <{hierarchical_name = "top", name = "top", node_id = 26 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s19.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 27 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.symbol.variable @s20.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.procedural_block @s21 <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.r, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 8 : i64, is_fixed_size = true, node_id = 34 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 2 : i64, stream_with_flags = array<i64: 0, 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "4'b101", node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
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


// CHECK: simulation.class.decl @[[C:.*]] id 1 <{{{.*}}simulation.class_bitstream_width = 4 : i64
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[NULL:.*]] = simulation.class.null
// CHECK: %[[STREAM:.*]] = simulation.container.create {{.*}}container_kind = #simulation.container_kind<queue>
// CHECK: %[[HANDLE:.*]] = simulation.ref.load %arg1
// CHECK: %[[ID:.*]] = simulation.class.id %[[HANDLE]]
// CHECK: %[[NULL_ID:.*]] = simulation.class.id %[[NULL]]
// CHECK: %[[IS_NULL:.*]] = arith.cmpi eq, %[[ID]], %[[NULL_ID]]
// CHECK: cf.cond_br %[[IS_NULL]], ^[[AFTER:bb[0-9]+]](%c0_i64, %c0_i64 : i64, i64), ^[[EXPORT:bb[0-9]+]]
// CHECK: ^[[EXPORT]]:
// CHECK: %[[BITS:.*]], %[[MATCHED:.*]], %{{.*}} = simulation.recursive.export_bitstream %[[HANDLE]] {{.*}} -> (!simulation.logic<4>, i1,
// CHECK: simulation.container.write %[[STREAM]]
// CHECK: streaming source has more bits than its fixed-size target
