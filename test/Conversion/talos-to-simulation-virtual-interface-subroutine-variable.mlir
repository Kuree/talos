// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface bus;
//   int b;
//   int \f.b ;
//   function static void f(input int b); endfunction
//   function static void g(input int b); endfunction
// endinterface
// initial begin v = z; z.f(3); z.g(4); x = v.f.b;
//   v.b = 5; v.\f.b = 6; end
// Through the virtual interface v, v.f.b is the argument of f, and v.b and
// v.\f.b are variables of the interface; the period of an escaped name is no
// separator (IEEE 1800-2023 5.6.1, 23.6, 25.9). The call of f stores the
// argument, which v.f.b can read, and that of g does not.

// CHECK-DAG: simulation.storage.decl [[B:[0-9]+]] {{.*}} hierarchy "top.z.b" {{.*}}simulation.virtual_interface_member = "b"
// CHECK-DAG: simulation.storage.decl [[ESCAPED:[0-9]+]] {{.*}} hierarchy "top.z.\\f.b " {{.*}}simulation.virtual_interface_member = "\\f.b "
// CHECK-DAG: simulation.storage.decl [[FB:[0-9]+]] {{.*}} hierarchy "top.z.f.b" {{.*}}simulation.virtual_interface_member = "f.b"
// CHECK: hierarchy "top.z.g.b"
// CHECK-NOT: simulation.virtual_interface_member
// CHECK: simulation.storage.decl

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[STORED:.+]] = simulation.context.storage %{{.+}}{{\[}}[[FB]]]
// CHECK-NEXT: simulation.ref.store %c3_i32 to %[[STORED]]

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.return{{$}}

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-DAG: %[[VB:.+]] = simulation.context.storage %{{.+}}{{\[}}[[B]]]
// CHECK-DAG: %[[VE:.+]] = simulation.context.storage %{{.+}}{{\[}}[[ESCAPED]]]
// CHECK-DAG: %[[VFB:.+]] = simulation.context.storage %{{.+}}{{\[}}[[FB]]]
// CHECK: simulation.ref.load %[[VFB]]
// CHECK: simulation.ref.store %c5_i32{{.*}} to %[[VB]]
// CHECK: simulation.ref.store %c6_i32{{.*}} to %[[VE]]

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.z <{hierarchical_name = "top.z", is_uninstantiated = false, name = "z", node_id = 6 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s7.bus <{hierarchical_name = "top.z", name = "bus", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.z, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s8.b <{hierarchical_name = "top.z.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s9.f.b <{hierarchical_name = "top.z.\\f.b ", lifetime = 1 : i32, name = "f.b", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.subroutine @s10.f <{default_lifetime = 1 : i32, hierarchical_name = "top.z.f", name = "f", node_id = 10 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 11 : i64}> {}
              talos.sv.symbol.formal_argument @s11.b <{direction = 0 : i32, hierarchical_name = "top.z.f.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
            talos.sv.symbol.subroutine @s12.g <{default_lifetime = 1 : i32, hierarchical_name = "top.z.g", name = "g", node_id = 13 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 14 : i64}> {}
              talos.sv.symbol.formal_argument @s13.b <{direction = 0 : i32, hierarchical_name = "top.z.g.b", lifetime = 1 : i32, name = "b", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
          }
        }
        talos.sv.symbol.variable @s14.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 16 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
        talos.sv.symbol.variable @s15.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 19 : i64}> {
            talos.sv.statement.list <{node_id = 20 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s14.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
                  talos.sv.expression.arbitrary_symbol <{node_id = 24 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.z, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 26 : i64, referenced_path = "top.z.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.z::@s7.bus::@s10.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.z.g", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.z::@s7.bus::@s12.g, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "top.bus.f.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.bus::@s20.f::@s21.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f.b"} {
                    talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s14.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 38 : i64, referenced_path = "top.bus.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.bus::@s18.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "b"} {
                    talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s14.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 43 : i64, referenced_path = "top.bus.\\f.b ", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.bus::@s19.f.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "\\f.b "} {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s14.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 45 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s17.bus <{hierarchical_name = "top.bus", name = "bus", node_id = 46 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.z, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.variable @s18.b <{hierarchical_name = "top.bus.b", lifetime = 1 : i32, name = "b", node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s19.f.b <{hierarchical_name = "top.bus.\\f.b ", lifetime = 1 : i32, name = "f.b", node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.subroutine @s20.f <{default_lifetime = 1 : i32, hierarchical_name = "top.bus.f", name = "f", node_id = 49 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 50 : i64}> {}
            talos.sv.symbol.formal_argument @s21.b <{direction = 0 : i32, hierarchical_name = "top.bus.f.b", lifetime = 1 : i32, name = "b", node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.subroutine @s22.g <{default_lifetime = 1 : i32, hierarchical_name = "top.bus.g", name = "g", node_id = 52 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 53 : i64}> {}
            talos.sv.symbol.formal_argument @s23.b <{direction = 0 : i32, hierarchical_name = "top.bus.g.b", lifetime = 1 : i32, name = "b", node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
      }
    }
  }
}
