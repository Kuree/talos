// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 25.5.4: a modport input expression `.pick(data[ix(0)])` whose
// index calls a stateful function must expand and evaluate the call at each
// read instead of binding permanently to the elaborated offset 0.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.call @unit_0(
// CHECK: simulation.array.extract_dynamic
// CHECK: simulation.call @unit_0(
// CHECK: simulation.array.extract_dynamic
// CHECK-NOT: talos.sv.

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!four = !talos.ranged_packed_array<3 : 0 x !bit>
module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.sink <{definition_kind = 0 : i32, node_id = 1 : i64}> {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, node_id = 2 : i64}> {}
  talos.sv.symbol.root @s3.$root <{node_id = 3 : i64}> {
    talos.sv.symbol.instance @s5.top <{node_id = 5 : i64}> {
      talos.sv.symbol.instance_body @s6.top <{name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.i <{node_id = 7 : i64, referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s8.bus <{name = "bus", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.variable @s9.data <{hierarchical_name = "top.i.data", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !four}> {}
            // unit_0: static function int ix(int n); if (n != 0) ix = n; endfunction
            talos.sv.symbol.subroutine @s10.ix <{name = "ix", node_id = 10 : i64, return_variable_path = "top.i.ix.ix", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.ix::@s12.ix, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 11 : i64}> {
                talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 10 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.i.ix.n", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.ix::@s11.n, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !int}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.i.ix.ix", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.ix::@s12.ix, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.i.ix.n", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.ix::@s11.n, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.symbol.formal_argument @s11.n <{direction = 0 : i32, hierarchical_name = "top.i.ix.n", lifetime = 1 : i32, node_id = 19 : i64, semantic_type = !int}> {}
              talos.sv.symbol.variable @s12.ix <{hierarchical_name = "top.i.ix.ix", lifetime = 1 : i32, node_id = 20 : i64, semantic_type = !int}> {}
            }
            talos.sv.symbol.modport @s13.rd <{name = "rd", node_id = 21 : i64}> {
              talos.sv.symbol.modport_port @s14.pick <{hierarchical_name = "top.i.rd.pick", node_id = 22 : i64}> attributes {direction = 0 : i32} {
                talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.i.data", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s9.data, semantic_type = !four}> attributes {is_signed = false} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ix", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.ix, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s15.u <{node_id = 27 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "top.u.p", formal_symbol = @s3.$root::@s5.top::@s6.top::@s15.u::@s16.sink::@s17.p, formal_type = !talos.untyped, is_ansi = false, is_net = false, node_id = 28 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 29 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.i, "">}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s16.sink <{name = "sink", node_id = 30 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s17.p <{node_id = 31 : i64}> {}
            talos.sv.symbol.variable @s18.a <{hierarchical_name = "top.u.a", lifetime = 1 : i32, node_id = 32 : i64, semantic_type = !bit}> {}
            talos.sv.symbol.variable @s19.b <{hierarchical_name = "top.u.b", lifetime = 1 : i32, node_id = 33 : i64, semantic_type = !bit}> {}
            // unit_1: reads p.pick twice
            talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top.u", node_id = 34 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 35 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.u.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s15.u::@s16.sink::@s18.a, semantic_type = !bit}> {}
                    talos.sv.expression.hierarchical_value <{node_id = 39 : i64, referenced_path = "top.i.rd.pick", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s13.rd::@s14.pick, semantic_type = !bit}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.u.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s15.u::@s16.sink::@s19.b, semantic_type = !bit}> {}
                    talos.sv.expression.hierarchical_value <{node_id = 43 : i64, referenced_path = "top.i.rd.pick", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s13.rd::@s14.pick, semantic_type = !bit}> {}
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
