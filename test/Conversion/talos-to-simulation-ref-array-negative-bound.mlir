// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.4.6: an element select of a fixed array passed by
// reference selects an element when the index is within the declared range,
// also when the range has negative bounds, and none when the index has an X or
// Z bit. The index is wider than 64 bits, so its bounds are sign-extended.
//
//   module top;
//     typedef int t [-1:1];
//     t a;
//     int k;
//     logic [1:0] x;
//     function automatic int f(const ref t r); return r[k]; endfunction
//     function automatic int g(const ref t r); return r[x]; endfunction
//     initial $display("%0d %0d", f(a), g(a));
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[HIGH:.+]] = arith.constant 1 : i65
// CHECK-DAG: %[[LOW:.+]] = arith.constant -1 : i65
// CHECK: %[[INDEX:.+]] = arith.extsi %{{.+}} : i32 to i65
// CHECK-NEXT: %[[ABOVE:.+]] = arith.cmpi sge, %[[INDEX]], %[[LOW]] : i65
// CHECK-NEXT: %[[BELOW:.+]] = arith.cmpi sle, %[[INDEX]], %[[HIGH]] : i65
// CHECK-NEXT: %[[VALID:.+]] = arith.andi %[[ABOVE]], %[[BELOW]] : i1
// CHECK: arith.select %[[VALID]],
// CHECK: simulation.reference_path.aggregate_element

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[BITS:.+]] = simulation.logic.to_bits
// CHECK: %[[UNKNOWN:.+]] = simulation.logic.case_difference_mask
// CHECK-NEXT: %[[KNOWN:.+]] = arith.cmpi eq, %[[UNKNOWN]], %{{.+}} : i65
// CHECK-NEXT: %[[BELOW1:.+]] = arith.cmpi sle,
// CHECK-NEXT: %[[VALID1:.+]] = arith.andi %[[BELOW1]], %[[KNOWN]] : i1
// CHECK: arith.select %[[VALID1]],
// CHECK: simulation.reference_path.aggregate_element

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
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> {
        }
        talos.sv.symbol.variable @s7.k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s8.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.subroutine @s9.f <{hierarchical_name = "top.f", name = "f", node_id = 9 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s11.f, semantic_type = !talos.subroutine<(!talos.ranged_unpacked_array<-1 : 1 x !int>) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 10 : i64}> {
            talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.f.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s10.r, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.k, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.r <{direction = 3 : i32, hierarchical_name = "top.f.r", is_const, name = "r", node_id = 14 : i64, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> {
          }
          talos.sv.symbol.variable @s11.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 15 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s12.g <{hierarchical_name = "top.g", name = "g", node_id = 16 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s14.g, semantic_type = !talos.subroutine<(!talos.ranged_unpacked_array<-1 : 1 x !int>) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 17 : i64}> {
            talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.g.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s13.r, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.x, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.r <{direction = 3 : i32, hierarchical_name = "top.g.r", is_const, name = "r", node_id = 21 : i64, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> {
          }
          talos.sv.symbol.variable @s14.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 22 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "%0d %0d", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 27 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_unpacked_array<-1 : 1 x !int>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

