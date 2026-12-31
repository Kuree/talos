// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface I;
//   typedef struct packed { logic [3:0] a; logic [3:0] b; } S;
//   typedef logic [7:0] T[2];
//   logic [3:0] a, b;
//   logic [7:0] c, d;
//   modport o(output .p(S'{a, b}), output .q(T'{c, d}));
// endinterface
// module sub(I.o x, input bit [1:0] i);
//   initial begin
//     x.p.a = 4'd1;
//     x.q[i] <= 8'd2;
//   end
// endmodule
// module top; I x(); bit [1:0] i; sub s(x, i); endmodule
//
// IEEE 1800-2023 7.4.5, 10.9, 25.5.4: a write to a member of an assignment
// pattern writes the operand of this member only, here `a` and not `b`. A
// variable index, read once, selects the operand, and an invalid index none.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[A:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK-SAME: simulation.descriptor_id = 0 : i64
// CHECK-SAME: %[[C:arg[0-9]+]]: !simulation.ref<
// CHECK-SAME: simulation.descriptor_id = 2 : i64
// CHECK-SAME: %[[D:arg[0-9]+]]: !simulation.ref<
// CHECK-SAME: simulation.descriptor_id = 3 : i64
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.ref.store %{{.+}} to %[[A]]
// CHECK: %[[READ:.+]] = simulation.net.read
// CHECK: %[[BITS:.+]] = simulation.packed.flatten %[[READ]]
// CHECK: %[[INDEX:.+]] = arith.extui %[[BITS]] : i2 to i65
// CHECK: %[[FIRST:.+]] = arith.cmpi eq, %[[INDEX]], %c0_i65
// CHECK: cf.cond_br %[[FIRST]], ^[[WRITEC:bb[0-9]+]], ^[[NEXT:bb[0-9]+]]
// CHECK: ^[[END:bb[0-9]+]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[WRITEC]]:
// CHECK: simulation.nba.enqueue %{{.+}} to %[[C]]
// CHECK-NEXT: cf.br ^[[END]]
// CHECK: ^[[NEXT]]:
// CHECK: %[[SECOND:.+]] = arith.cmpi eq, %[[INDEX]],
// CHECK: cf.cond_br %[[SECOND]], ^[[WRITED:bb[0-9]+]], ^[[END]]
// CHECK: ^[[WRITED]]:
// CHECK: simulation.nba.enqueue %{{.+}} to %[[D]]
// CHECK-NEXT: cf.br ^[[END]]

!nibble = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!byte = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!S = !talos.source_aggregate<"top.x", true, false, false, false, true, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !nibble}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !nibble}]>
!T = !talos.ranged_unpacked_array<0 : 1 x !byte>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> {}
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> {
        talos.sv.symbol.instance @s7.x <{hierarchical_name = "top.x", is_uninstantiated = false, name = "x", node_id = 7 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s8.I <{hierarchical_name = "top.x", name = "I", node_id = 8 : i64}> {
            talos.sv.type.type_alias @s9.S <{hierarchical_name = "top.x.S", name = "S", node_id = 9 : i64, semantic_type = !S}> attributes {vpi_source_type_identity = 0 : i64} {}
            talos.sv.type.type_alias @s10.T <{hierarchical_name = "top.x.T", name = "T", node_id = 10 : i64, semantic_type = !T}> attributes {vpi_source_type_identity = 1 : i64} {}
            talos.sv.symbol.variable @s11.a <{hierarchical_name = "top.x.a", lifetime = 1 : i32, name = "a", node_id = 11 : i64, semantic_type = !nibble}> {}
            talos.sv.symbol.variable @s12.b <{hierarchical_name = "top.x.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !nibble}> {}
            talos.sv.symbol.variable @s13.c <{hierarchical_name = "top.x.c", lifetime = 1 : i32, name = "c", node_id = 13 : i64, semantic_type = !byte}> {}
            talos.sv.symbol.variable @s14.d <{hierarchical_name = "top.x.d", lifetime = 1 : i32, name = "d", node_id = 14 : i64, semantic_type = !byte}> {}
            talos.sv.symbol.modport @s15.o <{hierarchical_name = "top.x.o", name = "o", node_id = 15 : i64}> {
              talos.sv.symbol.modport_port @s16.p <{hierarchical_name = "top.x.o.p", name = "p", node_id = 16 : i64, semantic_type = !S}> attributes {direction = 1 : i32, modport_explicit_connection} {
                talos.sv.expression.simple_assignment_pattern <{node_id = 17 : i64, semantic_type = !S}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.x.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s11.a, semantic_type = !nibble}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !nibble}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.x.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s12.b, semantic_type = !nibble}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 23 : i64, semantic_type = !nibble}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.symbol.modport_port @s17.q <{hierarchical_name = "top.x.o.q", name = "q", node_id = 24 : i64, semantic_type = !T}> attributes {direction = 1 : i32, modport_explicit_connection} {
                talos.sv.expression.simple_assignment_pattern <{node_id = 25 : i64, semantic_type = !T}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !byte}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.x.c", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s13.c, semantic_type = !byte}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 28 : i64, semantic_type = !byte}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !byte}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.x.d", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s14.d, semantic_type = !byte}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !byte}> attributes {is_signed = false} {}
                  }
                }
              }
            }
            talos.sv.type.packed_struct_type @s25 <{hierarchical_name = "top.x", node_id = 58 : i64, semantic_type = !S}> {
              talos.sv.symbol.field @s26.a <{bit_offset = 4 : i64, field_index = 0 : i64, hierarchical_name = "top.x.a", name = "a", node_id = 59 : i64, semantic_type = !nibble}> {}
              talos.sv.symbol.field @s27.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.x.b", name = "b", node_id = 60 : i64, semantic_type = !nibble}> {}
            }
          }
        }
        talos.sv.symbol.variable @s18.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
        talos.sv.symbol.instance @s19.s <{hierarchical_name = "top.s", is_uninstantiated = false, name = "s", node_id = 33 : i64, referenced_path = "sub", referenced_symbol = @s1.sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "x", formal_ordinal = 0 : i64, formal_path = "top.s.x", formal_symbol = @s3.$root::@s5.top::@s6.top::@s19.s::@s20.sub::@s21.x, formal_type = !talos.untyped, interface_instance_path = "top.x", interface_instance_symbol = @s3.$root::@s5.top::@s6.top::@s7.x, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 34 : i64, provenance = 0 : i32, selected_modport = "o"}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 35 : i64, referenced_path = "top.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.x, "">}> attributes {is_signed = false} {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 1 : i64, formal_path = "top.s.i", formal_symbol = @s3.$root::@s5.top::@s6.top::@s19.s::@s20.sub::@s22.i, formal_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, internal_path = "top.s.i", internal_symbol = @s3.$root::@s5.top::@s6.top::@s19.s::@s20.sub::@s23.i, is_ansi = true, is_net = true, node_id = 36 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s18.i, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s20.sub <{hierarchical_name = "top.s", name = "sub", node_id = 38 : i64}> {
            talos.sv.symbol.interface_port @s21.x <{hierarchical_name = "top.s.x", name = "x", node_id = 39 : i64}> {}
            talos.sv.symbol.port @s22.i <{direction = 0 : i32, hierarchical_name = "top.s.i", name = "i", node_id = 40 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
            talos.sv.symbol.net @s23.i <{hierarchical_name = "top.s.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 41 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
            talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top.s", node_id = 42 : i64, procedure_kind = 0 : i32}> {
              talos.sv.statement.block <{node_id = 43 : i64}> {
                talos.sv.statement.list <{node_id = 44 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 47 : i64, referenced_path = "top.x.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s25::@s26.a, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 4 : i64} {
                        talos.sv.expression.hierarchical_value <{node_id = 48 : i64, referenced_path = "top.x.o.p", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s15.o::@s16.p, semantic_type = !S}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.conversion <{node_id = 49 : i64, semantic_type = !nibble}> attributes {folded_constant = "4'b1", is_implicit = true, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 50 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                      }
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 52 : i64, semantic_type = !byte}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !byte}> attributes {is_signed = false} {
                        talos.sv.expression.hierarchical_value <{node_id = 54 : i64, referenced_path = "top.x.o.q", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s15.o::@s17.q, semantic_type = !T}> attributes {is_signed = false} {}
                        talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.s.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s19.s::@s20.sub::@s23.i, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.conversion <{node_id = 56 : i64, semantic_type = !byte}> attributes {folded_constant = "8'd2", is_implicit = true, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "8'd2", node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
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
  }
}

