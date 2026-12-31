// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class C; int a[2]; endclass
// module top; C p; int i, d;
//   always @* p.a[i] = d;
//   always @* p.a[i] += d;
//   always @* d = p.a[i]++;
// endmodule
// IEEE 1800-2023 9.4.2.2: @* leaves out a property that is only the target of
// an assignment, but not the index in it. An increment that is an operand reads
// the property.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<!simulation.class_handle<
// CHECK-SAME: %[[I:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: %[[D:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %[[D]], %[[I]] edges [0, 0]
// CHECK-NOT: simulation.managed.watch
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<!simulation.class_handle<
// CHECK-SAME: %[[I:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: %[[D:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %[[P]], %[[I]], %[[D]] edges [0, 0, 0]
// CHECK-NOT: simulation.managed.watch
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<!simulation.class_handle<
// CHECK-SAME: %[[I:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK: %[[FIELD:.+]] = simulation.class.field_ref
// CHECK: %[[A:.+]] = simulation.managed.watch field %[[FIELD]]
// CHECK: simulation.suspend.any %[[P]], %[[A]], %[[I]] edges [0, 0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
!c = !talos.class_handle<@s1.$root::@s2::@s3.C>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !c, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s25.this}> {
        talos.sv.symbol.class_property @s4.a <{hierarchical_name = "C::a", name = "a", node_id = 4 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> {}
        talos.sv.symbol.variable @s25.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 63 : i64, semantic_type = !c}> {}
      }
    }
    talos.sv.symbol.instance @s17.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 25 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s18.top <{hierarchical_name = "top", name = "top", node_id = 26 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s19.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 27 : i64, semantic_type = !c}> {}
        talos.sv.symbol.variable @s20.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 28 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s21.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 29 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 31 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 32 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "C::a", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> attributes {is_signed = false, member_name = "a"} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.p, semantic_type = !c}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s21.d, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 41 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 42 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 45 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 46 : i64, referenced_path = "C::a", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> attributes {is_signed = false, member_name = "a"} {
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.p, semantic_type = !c}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.binary_op <{node_id = 49 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.l_value_reference <{node_id = 50 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s21.d, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 52 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 53 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 54 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s21.d, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.unary_op <{node_id = 58 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 59 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.member_access <{node_id = 60 : i64, referenced_path = "C::a", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> attributes {is_signed = false, member_name = "a"} {
                      talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.p, semantic_type = !c}> attributes {is_signed = false} {}
                    }
                    talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.i, semantic_type = !int}> attributes {is_signed = true} {}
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
