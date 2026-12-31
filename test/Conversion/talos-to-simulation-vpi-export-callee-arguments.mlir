// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

// function int plus(input int s); return s + 1; endfunction
// function int ex(input int n); return plus(n); endfunction  // exported
// function int shared(input int k); return k + 2; endfunction
// function int both(input int m); return shared(m); endfunction  // exported
// initial r = both(3);
// VPI can watch the static arguments of the functions that only a call from C
// can run: each call stores them (IEEE 1800-2023 13.4.2, 35.7, 38.36.1). HDL
// calls the other two, so their arguments have no store and are marked, as is
// each return value.

// CHECK-DAG: simulation.storage.decl [[S:[0-9]+]] {{.*}} hierarchy "top.plus.s" {{.*}}simulation.subroutine_storage}
// CHECK-DAG: simulation.storage.decl [[N:[0-9]+]] {{.*}} hierarchy "top.ex.n" {{.*}}simulation.subroutine_storage}
// CHECK-DAG: simulation.storage.decl {{.*}} hierarchy "top.shared.k" {{.*}}simulation.unstored_variable
// CHECK-DAG: simulation.storage.decl {{.*}} hierarchy "top.both.m" {{.*}}simulation.unstored_variable
// CHECK-DAG: simulation.storage.decl {{.*}} hierarchy "top.shared.shared" {{.*}}simulation.unstored_variable

// CHECK: simulation.func private @unit_0(%{{[^ ]+}}: !simulation.context {{.*}}, %[[ARG:[^ :]+]]: i32
// CHECK: %[[VS:.+]] = simulation.context.storage %{{.+}}{{\[}}[[S]]]
// CHECK-NEXT: simulation.ref.store %[[ARG]] to %[[VS]]
// CHECK: simulation.func {{.*}}@unit_1(%{{[^ ]+}}: !simulation.context {{.*}}, %[[ARG1:[^ :]+]]: i32
// CHECK: %[[VN:.+]] = simulation.context.storage %{{.+}}{{\[}}[[N]]]
// CHECK-NEXT: simulation.ref.store %[[ARG1]] to %[[VN]]

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.plus <{default_lifetime = 1 : i32, hierarchical_name = "top.plus", name = "plus", node_id = 6 : i64, return_variable_path = "top.plus.plus", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.plus::@s8.plus, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.binary_op <{node_id = 8 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.plus.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.plus::@s7.s, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s7.s <{direction = 0 : i32, hierarchical_name = "top.plus.s", lifetime = 1 : i32, name = "s", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.plus <{hierarchical_name = "top.plus.plus", is_compiler_generated, lifetime = 1 : i32, name = "plus", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s9.ex <{default_lifetime = 1 : i32, dpi_export_c_identifier = "ex", hierarchical_name = "top.ex", name = "ex", node_id = 13 : i64, return_variable_path = "top.ex.ex", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.ex::@s11.ex, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 14 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "plus", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 15 : i64, referenced_path = "top.plus", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.plus, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.ex.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.ex::@s10.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s10.n <{direction = 0 : i32, hierarchical_name = "top.ex.n", lifetime = 1 : i32, name = "n", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s11.ex <{hierarchical_name = "top.ex.ex", is_compiler_generated, lifetime = 1 : i32, name = "ex", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s12.shared <{default_lifetime = 1 : i32, hierarchical_name = "top.shared", name = "shared", node_id = 19 : i64, return_variable_path = "top.shared.shared", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.shared::@s14.shared, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 20 : i64}> {
            talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.shared.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.shared::@s13.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s13.k <{direction = 0 : i32, hierarchical_name = "top.shared.k", lifetime = 1 : i32, name = "k", node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s14.shared <{hierarchical_name = "top.shared.shared", is_compiler_generated, lifetime = 1 : i32, name = "shared", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s15.both <{default_lifetime = 1 : i32, dpi_export_c_identifier = "both", hierarchical_name = "top.both", name = "both", node_id = 26 : i64, return_variable_path = "top.both.both", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s15.both::@s17.both, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 27 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shared", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.shared", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.shared, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.both.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.both::@s16.m, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s16.m <{direction = 0 : i32, hierarchical_name = "top.both.m", lifetime = 1 : i32, name = "m", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s17.both <{hierarchical_name = "top.both.both", is_compiler_generated, lifetime = 1 : i32, name = "both", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 32 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "both", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_path = "top.both", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.both, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}

