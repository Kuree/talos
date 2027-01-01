// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --verify-diagnostics

// interface bus; function static int f(input int x); x++; endfunction endinterface
// initial v.f.f = 1;
// A call of f would return this value (IEEE 1800-2023 13.4.1, 25.9), but the
// code of f doesn't name its variable, and so f returns the default value.

module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.z <{hierarchical_name = "top.z", is_uninstantiated = false, name = "z", node_id = 6 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s7.bus <{hierarchical_name = "top.z", name = "bus", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.z, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.subroutine @s8.f <{default_lifetime = 1 : i32, hierarchical_name = "top.z.f", name = "f", node_id = 8 : i64, return_variable_path = "top.z.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s6.z::@s7.bus::@s8.f::@s10.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
                talos.sv.expression.unary_op <{node_id = 10 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.z.f.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.z::@s7.bus::@s8.f::@s9.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.symbol.formal_argument @s9.x <{direction = 0 : i32, hierarchical_name = "top.z.f.x", lifetime = 1 : i32, name = "x", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.z.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
          }
        }
        talos.sv.symbol.variable @s11.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 14 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 15 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.z, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              // expected-error@+1 {{the return variable of a static function cannot be named through a virtual interface}}
              talos.sv.expression.member_access <{node_id = 19 : i64, referenced_path = "top.bus.f.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.bus::@s14.f::@s16.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f.f"} {
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.z, "">}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.instance_body @s13.bus <{hierarchical_name = "top.bus", name = "bus", node_id = 22 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.z, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.subroutine @s14.f <{default_lifetime = 1 : i32, hierarchical_name = "top.bus.f", name = "f", node_id = 23 : i64, return_variable_path = "top.bus.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s13.bus::@s14.f::@s16.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
              talos.sv.expression.unary_op <{node_id = 25 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.bus.f.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.bus::@s14.f::@s15.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.formal_argument @s15.x <{direction = 0 : i32, hierarchical_name = "top.bus.f.x", lifetime = 1 : i32, name = "x", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s16.f <{hierarchical_name = "top.bus.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
      }
    }
  }
}
