// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// sequence s(local output int o, p, q, r, t, u);
//   @(posedge clk) (a, o=d, p=d, q=d, r=d, t=d, u=d+5) ##1 1;
// endsequence
// cover property (@(posedge clk) s(o, p, q, r, t, u).triggered
//                                ##1 (o == 7 && u == 12)) $display("covered");
// Each match item, from the first to the last, hands the value that it had a
// tick before the end point to the next element (IEEE 1800-2023 16.10,
// 16.13.6). With six items the operation has more operands than a small vector
// holds inline.

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[TICK:bb[0-9]+]](
// CHECK: ^[[TICK]](%{{.+}}: i64, %[[O:.+]]: i32, %[[U:.+]]: i32):
// CHECK: %[[C7:.+]] = arith.constant {{.*}}7 : i32
// CHECK-NEXT: arith.cmpi eq, %[[O]], %[[C7]] : i32
// CHECK: cf.cond_br %{{.+}}, ^{{.+}}, ^[[LAST:bb[0-9]+]](%[[U]] : i32)
// CHECK: ^[[LAST]](%[[UL:.+]]: i32):
// CHECK-NEXT: %[[C12:.+]] = arith.constant {{.*}}12 : i32
// CHECK-NEXT: arith.cmpi eq, %[[UL]], %[[C12]] : i32
// CHECK: %[[ENDED:.+]] = simulation.event.triggered
// CHECK: cf.cond_br %[[ENDED]], ^[[SAVE:bb[0-9]+]], ^bb1(
// CHECK: ^[[SAVE]]:
// CHECK-NEXT: %[[D:.+]] = simulation.assert.clocked_sample_read {{.*}} depth 1 age 0
// CHECK-NEXT: %[[C5:.+]] = arith.constant {{.*}}5 : i32
// CHECK-NEXT: %[[D5:.+]] = arith.addi %[[D]], %[[C5]] : i32
// CHECK: cf.br ^bb1(%{{.+}}, %[[D]], %[[D5]] : i64, i32, i32)

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s7.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.sequence @s8.s <{has_default_instance = false, hierarchical_name = "top.s", name = "s", node_id = 8 : i64, port_count = 6 : i64, port_paths = ["top.s.o", "top.s.p", "top.s.q", "top.s.r", "top.s.t", "top.s.u"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u]}> {
          talos.sv.symbol.assertion_port @s9.o <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.o", is_local_variable = true, name = "o", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.assertion_port @s10.p <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.p", is_local_variable = true, name = "p", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.assertion_port @s11.q <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.q", is_local_variable = true, name = "q", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.assertion_port @s12.r <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.r", is_local_variable = true, name = "r", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.assertion_port @s13.t <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.t", is_local_variable = true, name = "t", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.assertion_port @s14.u <{direction = 1 : i32, has_default_value = false, hierarchical_name = "top.s.u", is_local_variable = true, name = "u", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s28.o <{formal_port_path = "top.s.o", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, hierarchical_name = "top.s.o", name = "o", node_id = 169 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s41.o <{formal_port_path = "top.s.o", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, hierarchical_name = "top.s.o", name = "o", node_id = 170 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s29.p <{formal_port_path = "top.s.p", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, hierarchical_name = "top.s.p", name = "p", node_id = 171 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s42.p <{formal_port_path = "top.s.p", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, hierarchical_name = "top.s.p", name = "p", node_id = 172 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s30.q <{formal_port_path = "top.s.q", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, hierarchical_name = "top.s.q", name = "q", node_id = 173 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s43.q <{formal_port_path = "top.s.q", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, hierarchical_name = "top.s.q", name = "q", node_id = 174 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s31.r <{formal_port_path = "top.s.r", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, hierarchical_name = "top.s.r", name = "r", node_id = 175 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s44.r <{formal_port_path = "top.s.r", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, hierarchical_name = "top.s.r", name = "r", node_id = 176 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s32.t <{formal_port_path = "top.s.t", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, hierarchical_name = "top.s.t", name = "t", node_id = 177 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s45.t <{formal_port_path = "top.s.t", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, hierarchical_name = "top.s.t", name = "t", node_id = 178 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s33.u <{formal_port_path = "top.s.u", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u, hierarchical_name = "top.s.u", name = "u", node_id = 179 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.local_assertion_var @s46.u <{formal_port_path = "top.s.u", formal_port_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u, hierarchical_name = "top.s.u", name = "u", node_id = 180 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.property @s15.prop <{has_default_instance = true, hierarchical_name = "top.prop", name = "prop", node_id = 45 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
          talos.sv.symbol.local_assertion_var @s16.o <{hierarchical_name = "top.prop.o", name = "o", node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.symbol.local_assertion_var @s17.p <{hierarchical_name = "top.prop.p", name = "p", node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.symbol.local_assertion_var @s18.q <{hierarchical_name = "top.prop.q", name = "q", node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.symbol.local_assertion_var @s19.r <{hierarchical_name = "top.prop.r", name = "r", node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.symbol.local_assertion_var @s20.t <{hierarchical_name = "top.prop.t", name = "t", node_id = 50 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.symbol.local_assertion_var @s21.u <{hierarchical_name = "top.prop.u", name = "u", node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_declaration} {}
          talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 6 : i64, local_variable_has_initializer = array<i64: 0, 0, 0, 0, 0, 0>, local_variable_paths = ["top.prop.o", "top.prop.p", "top.prop.q", "top.prop.r", "top.prop.t", "top.prop.u"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s15.prop::@s22.o, @s1.$root::@s3.top::@s4.top::@s15.prop::@s23.p, @s1.$root::@s3.top::@s4.top::@s15.prop::@s24.q, @s1.$root::@s3.top::@s4.top::@s15.prop::@s25.r, @s1.$root::@s3.top::@s4.top::@s15.prop::@s26.t, @s1.$root::@s3.top::@s4.top::@s15.prop::@s27.u], node_id = 52 : i64, referenced_path = "top.prop", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop, semantic_type = !talos.property}> {
            talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 53 : i64}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 54 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 55 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_scope_path = "top.prop", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop}> {
                  talos.sv.expression.assertion_instance <{argument_count = 6 : i64, argument_formal_paths = ["top.s.o", "top.s.p", "top.s.q", "top.s.r", "top.s.t", "top.s.u"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u], argument_kinds = array<i64: 0, 0, 0, 0, 0, 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 6 : i64, local_variable_has_initializer = array<i64: 0, 0, 0, 0, 0, 0>, local_variable_paths = ["top.s.o", "top.s.p", "top.s.q", "top.s.r", "top.s.t", "top.s.u"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s28.o, @s1.$root::@s3.top::@s4.top::@s8.s::@s29.p, @s1.$root::@s3.top::@s4.top::@s8.s::@s30.q, @s1.$root::@s3.top::@s4.top::@s8.s::@s31.r, @s1.$root::@s3.top::@s4.top::@s8.s::@s32.t, @s1.$root::@s3.top::@s4.top::@s8.s::@s33.u], node_id = 56 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s, semantic_type = !talos.sequence}> {
                    talos.sv.assertion.clocking <{node_id = 57 : i64}> {
                      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 58 : i64}> {
                        talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                      }
                      talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 60 : i64}> {
                        talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 6 : i64, node_id = 61 : i64, repetition_is_unbounded = false}> {
                          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 62 : i64, repetition_is_unbounded = false}> {
                            talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 64 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.s.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s28.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 67 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.s.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s29.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.s.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s30.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.s.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s31.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 76 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.s.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s32.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.s.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s33.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            talos.sv.expression.binary_op <{node_id = 81 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                              talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                              talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 83 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                            }
                          }
                        }
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 84 : i64, repetition_is_unbounded = false}> {
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 85 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.prop.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s22.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.prop.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s23.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.prop.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s24.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.prop.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s25.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "top.prop.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s26.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "top.prop.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s27.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 92 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 93 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.binary_op <{node_id = 94 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                    talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.prop.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s22.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 96 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.binary_op <{node_id = 97 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                    talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.prop.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s27.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "12", is_declared_unsized = true, node_id = 99 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.local_assertion_var @s22.o <{hierarchical_name = "top.prop.o", name = "o", node_id = 157 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s16.o} {}
          talos.sv.symbol.local_assertion_var @s35.o <{hierarchical_name = "top.prop.o", name = "o", node_id = 158 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s16.o} {}
          talos.sv.symbol.local_assertion_var @s23.p <{hierarchical_name = "top.prop.p", name = "p", node_id = 159 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s17.p} {}
          talos.sv.symbol.local_assertion_var @s36.p <{hierarchical_name = "top.prop.p", name = "p", node_id = 160 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s17.p} {}
          talos.sv.symbol.local_assertion_var @s24.q <{hierarchical_name = "top.prop.q", name = "q", node_id = 161 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s18.q} {}
          talos.sv.symbol.local_assertion_var @s37.q <{hierarchical_name = "top.prop.q", name = "q", node_id = 162 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s18.q} {}
          talos.sv.symbol.local_assertion_var @s25.r <{hierarchical_name = "top.prop.r", name = "r", node_id = 163 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s19.r} {}
          talos.sv.symbol.local_assertion_var @s38.r <{hierarchical_name = "top.prop.r", name = "r", node_id = 164 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s19.r} {}
          talos.sv.symbol.local_assertion_var @s26.t <{hierarchical_name = "top.prop.t", name = "t", node_id = 165 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s20.t} {}
          talos.sv.symbol.local_assertion_var @s39.t <{hierarchical_name = "top.prop.t", name = "t", node_id = 166 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s20.t} {}
          talos.sv.symbol.local_assertion_var @s27.u <{hierarchical_name = "top.prop.u", name = "u", node_id = 167 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s21.u} {}
          talos.sv.symbol.local_assertion_var @s40.u <{hierarchical_name = "top.prop.u", name = "u", node_id = 168 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {assertion_local_source = @s1.$root::@s3.top::@s4.top::@s15.prop::@s21.u} {}
        }
        talos.sv.symbol.procedural_block @s34 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 101 : i64}> {
            talos.sv.assertion.clocking <{node_id = 102 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 103 : i64}> {
                talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 105 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 6 : i64, local_variable_has_initializer = array<i64: 0, 0, 0, 0, 0, 0>, local_variable_paths = ["top.prop.o", "top.prop.p", "top.prop.q", "top.prop.r", "top.prop.t", "top.prop.u"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s15.prop::@s35.o, @s1.$root::@s3.top::@s4.top::@s15.prop::@s36.p, @s1.$root::@s3.top::@s4.top::@s15.prop::@s37.q, @s1.$root::@s3.top::@s4.top::@s15.prop::@s38.r, @s1.$root::@s3.top::@s4.top::@s15.prop::@s39.t, @s1.$root::@s3.top::@s4.top::@s15.prop::@s40.u], node_id = 106 : i64, referenced_path = "top.prop", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop, semantic_type = !talos.property}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 107 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 108 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 109 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_scope_path = "top.prop", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop}> {
                        talos.sv.expression.assertion_instance <{argument_count = 6 : i64, argument_formal_paths = ["top.s.o", "top.s.p", "top.s.q", "top.s.r", "top.s.t", "top.s.u"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u], argument_kinds = array<i64: 0, 0, 0, 0, 0, 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 6 : i64, local_variable_has_initializer = array<i64: 0, 0, 0, 0, 0, 0>, local_variable_paths = ["top.s.o", "top.s.p", "top.s.q", "top.s.r", "top.s.t", "top.s.u"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s41.o, @s1.$root::@s3.top::@s4.top::@s8.s::@s42.p, @s1.$root::@s3.top::@s4.top::@s8.s::@s43.q, @s1.$root::@s3.top::@s4.top::@s8.s::@s44.r, @s1.$root::@s3.top::@s4.top::@s8.s::@s45.t, @s1.$root::@s3.top::@s4.top::@s8.s::@s46.u], node_id = 110 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s, semantic_type = !talos.sequence}> {
                          talos.sv.assertion.clocking <{node_id = 111 : i64}> {
                            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 112 : i64}> {
                              talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                            }
                            talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 114 : i64}> {
                              talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 6 : i64, node_id = 115 : i64, repetition_is_unbounded = false}> {
                                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 116 : i64, repetition_is_unbounded = false}> {
                                  talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 118 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.s.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s41.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 121 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.s.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s42.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 124 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.s.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s43.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 127 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.s.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s44.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 130 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.s.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s45.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 132 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                }
                                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 133 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                  talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.s.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s46.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  talos.sv.expression.binary_op <{node_id = 135 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                                    talos.sv.expression.named_value <{node_id = 136 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 137 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                                  }
                                }
                              }
                              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 138 : i64, repetition_is_unbounded = false}> {
                                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 139 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                              }
                            }
                          }
                          talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.prop.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s35.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.prop.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s36.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.named_value <{node_id = 142 : i64, referenced_path = "top.prop.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s37.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.prop.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s38.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "top.prop.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s39.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.named_value <{node_id = 145 : i64, referenced_path = "top.prop.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s40.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 146 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.binary_op <{node_id = 147 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                        talos.sv.expression.binary_op <{node_id = 148 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                          talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "top.prop.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s35.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 150 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                        talos.sv.expression.binary_op <{node_id = 151 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                          talos.sv.expression.named_value <{node_id = 152 : i64, referenced_path = "top.prop.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.prop::@s40.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                          talos.sv.expression.integer_literal <{constant_value = "12", is_declared_unsized = true, node_id = 153 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 154 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 155 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "covered", node_id = 156 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
              }
            }
          }
        }
      }
    }
  }
  talos.sv.source.assertion_body <{declaration = @s1.$root::@s3.top::@s4.top::@s8.s, node_id = 15 : i64}> {
    talos.sv.assertion.clocking <{node_id = 16 : i64}> {
      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 17 : i64}> {
        talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
      }
      talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 19 : i64}> {
        talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 6 : i64, node_id = 20 : i64, repetition_is_unbounded = false}> {
          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.s.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s9.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.s.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s10.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.s.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s11.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.s.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s12.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.s.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s13.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.s.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s::@s14.u, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.binary_op <{node_id = 40 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 43 : i64, repetition_is_unbounded = false}> {
          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
        }
      }
    }
  }
}

