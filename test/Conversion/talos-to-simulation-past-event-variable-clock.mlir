// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The clock of a $past can be an event that an array, a structure or a variable
// holds. The sampler waits for the event that is there at that moment, and
// samples when it is triggered, not when the variable changes
// (IEEE 1800-2023 15.5.5.1, 16.9.3).
//
//   module m;
//     typedef struct { event b; } s_t;
//     event e[2];
//     s_t s;
//     event h;
//     int n;
//     int a0, a1, a2;
//     initial h = e[0];
//     initial begin
//       a0 = $past(n, 1, , @(e[1]));
//       a1 = $past(n, 1, , @(s.b));
//       a2 = $past(n, 1, , @(h));
//     end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_1.$clocked_sample
// CHECK: %[[PART:.*]] = simulation.ref.subelement %arg2{{\[\[}}1]]
// CHECK-NEXT: %[[EVENT:.*]] = simulation.ref.load %[[PART]] : !simulation.ref<!simulation.event>
// CHECK-NEXT: %[[TRIGGER:.*]] = simulation.observer.bind {{.*}} values(%[[EVENT]], %[[EVENT]] : !simulation.event, !simulation.event)
// CHECK: simulation.suspend.observe %[[TRIGGER]]
// CHECK: simulation.assert.clocked_sample_update

// CHECK-LABEL: simulation.func private @unit_1.$clocked_sample
// CHECK: %[[PART:.*]] = simulation.ref.subelement %arg2{{\[\[}}0]]
// CHECK-NEXT: %[[EVENT:.*]] = simulation.ref.load %[[PART]] : !simulation.ref<!simulation.event>
// CHECK-NEXT: %[[TRIGGER:.*]] = simulation.observer.bind {{.*}} values(%[[EVENT]], %[[EVENT]] : !simulation.event, !simulation.event)
// CHECK: simulation.suspend.observe %[[TRIGGER]]
// CHECK: simulation.assert.clocked_sample_update

// CHECK-LABEL: simulation.func private @unit_1.$clocked_sample
// CHECK: %[[EVENT:.*]] = simulation.ref.load %arg2 : !simulation.ref<!simulation.event>
// CHECK-NEXT: simulation.suspend.event %[[EVENT]]
// CHECK: simulation.assert.clocked_sample_update

module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.type_alias @s5.s_t <{hierarchical_name = "m.s_t", name = "s_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 1, 0, 0, [{name = "b", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.m::@s5.s_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s6.e <{hierarchical_name = "m.e", lifetime = 1 : i32, name = "e", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
        }
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "m.s", lifetime = 1 : i32, name = "s", node_id = 7 : i64, semantic_type = !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 1, 0, 0, [{name = "b", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.m::@s5.s_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s8.h <{hierarchical_name = "m.h", lifetime = 1 : i32, name = "h", node_id = 8 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s9.n <{hierarchical_name = "m.n", lifetime = 1 : i32, name = "n", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s10.a0 <{hierarchical_name = "m.a0", lifetime = 1 : i32, name = "a0", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s11.a1 <{hierarchical_name = "m.a1", lifetime = 1 : i32, name = "a1", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s12.a2 <{hierarchical_name = "m.a2", lifetime = 1 : i32, name = "a2", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "m", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "m.h", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s8.h, semantic_type = !talos.event}> attributes {is_signed = false} {
              }
              talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "m.e", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.e, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "m", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 21 : i64}> {
            talos.sv.statement.list <{node_id = 22 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "m.a0", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.a0, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "m.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s9.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 29 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.clocking_event <{node_id = 30 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                      talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 31 : i64}> {
                        talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
                          talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "m.e", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.e, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                          }
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "m.a1", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s11.a1, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "m.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s9.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 41 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.clocking_event <{node_id = 42 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                      talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 43 : i64}> {
                        talos.sv.expression.member_access <{node_id = 44 : i64, referenced_path = "m.b", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s15::@s16.b, semantic_type = !talos.event}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                          talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "m.s", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.s, semantic_type = !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 1, 0, 0, [{name = "b", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.m::@s5.s_t], path = array<i64>}]} {
                          }
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "m.a2", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s12.a2, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "m.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s9.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 52 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.clocking_event <{node_id = 53 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                      talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 54 : i64}> {
                        talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "m.h", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s8.h, semantic_type = !talos.event}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s15 <{hierarchical_name = "m", node_id = 56 : i64, semantic_type = !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 1, 0, 0, [{name = "b", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>}> {
          talos.sv.symbol.field @s16.b <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "m.b", name = "b", node_id = 57 : i64, semantic_type = !talos.event}> {
          }
        }
      }
    }
  }
}
