// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A class handle may be one of the events of a list or have an iff condition
// (IEEE 1800-2023 9.4.2, 9.4.2.3). The wait compares the number of the object,
// so a write of another object is the event.
//
//   always @(h iff i > 0 or i) b <= 1;

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[H:.+]] = simulation.ref.load %arg3 : !simulation.ref<!simulation.class_handle<
// CHECK-NEXT: %[[OBJECT:.+]] = simulation.class.id %[[H]]
// CHECK-NEXT: %[[HANDLE:.+]] = simulation.observer.bind @[[READ:observer_[0-9_]+]] values(%arg3
// CHECK: simulation.suspend.observe %[[HANDLE]], %{{.+}}, %[[OBJECT]], {{.+}} conditions 1 edges [0, 0] indices [0, -1]
// CHECK: simulation.func private @[[READ]](
// CHECK-NEXT: %[[H:.+]] = simulation.ref.load %arg1
// CHECK-NEXT: %[[OBJECT:.+]] = simulation.class.id %[[H]]
// CHECK-NEXT: simulation.return %[[OBJECT]] : i64

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s22.this}> {
          talos.sv.symbol.subroutine @s6.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 7 : i64}> {}
          }
          talos.sv.symbol.subroutine @s7.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 9 : i64}> {}
          }
          talos.sv.symbol.subroutine @s8.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 11 : i64}> {}
          }
          talos.sv.symbol.subroutine @s9.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 12 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 13 : i64}> {}
          }
          talos.sv.symbol.subroutine @s10.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 14 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 15 : i64}> {}
            talos.sv.symbol.formal_argument @s11.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 16 : i64, semantic_type = !talos.string}> {}
          }
          talos.sv.symbol.subroutine @s12.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 17 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 18 : i64}> {}
            talos.sv.symbol.formal_argument @s13.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.subroutine @s14.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 20 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 21 : i64}> {}
            talos.sv.symbol.formal_argument @s15.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 22 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.subroutine @s16.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 24 : i64}> {}
            talos.sv.symbol.formal_argument @s17.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 25 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.variable @s22.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 45 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s18.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s19.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 27 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s20.h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        talos.sv.symbol.procedural_block @s21 <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 30 : i64}> {
            talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 31 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = true, node_id = 32 : i64}> {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.h, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
                talos.sv.expression.binary_op <{node_id = 34 : i64, operator_kind = 14 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 37 : i64}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 40 : i64, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.b, semantic_type = !logic}> {}
                talos.sv.expression.conversion <{node_id = 42 : i64, semantic_type = !logic}> attributes {folded_constant = "1'b1", is_implicit = true} {
                  talos.sv.expression.conversion <{node_id = 43 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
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

