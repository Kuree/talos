// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.mlir
// RUN: FileCheck %s --check-prefix=DEFAULT < %t.mlir
// RUN: talos-opt %t.mlir --canonicalize --cse | FileCheck %s --check-prefix=DEFAULT
// RUN: talos-opt %t.mlir --test-talos-print-coverage-schema -o /dev/null 2>&1 | FileCheck %s --check-prefix=SCHEMA
// RUN: talos-opt %t.mlir --convert-talos-sim-processes-to-llvm-coroutines | talos-translate --mlir-to-llvmir | opt -S -passes=verify -o /dev/null
// RUN: talos-opt %t.mlir --encode-talos-sim-to-bytecode='vpi=off' -o /dev/null

// Resolved semantic IR for sample(ref int live = value), IEEE 19.8.1 and
// 13.5.3. The enclosing-scope source lookup remains separately XFAIL in
// functional-sample-ref-default-slang-xfail.sv. A default contributes a scalar
// FormalDefault result to the sample batch while retaining its live reference.
// DEFAULT: %[[REF:[0-9]+]] = simulation.argument_ref.from_ref
// DEFAULT: %[[VALUE:[0-9]+]] = simulation.argument_ref.load %[[REF]] : !simulation.argument_ref<i32> -> i32
// DEFAULT: simulation.covergroup.sample {{.*}} values[%[[VALUE]], {{%[0-9]+}}] ids [{{[1-9][0-9]*}}, {{[1-9][0-9]*}}]
// SCHEMA-DAG: functional_formal {{.*}} name=live kind=2 direction=2 result_kind=2 flags=1 {{.*}} default_expression=[[EXPR:[1-9][0-9]*]]
// SCHEMA-DAG: functional_expression id=[[EXPR]] {{.*}} owner_kind=6 role=17 result_kind=2 {{.*}} phase=2

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.ref_default <{definition_kind = 0 : i32, hierarchical_name = "ref_default", name = "ref_default", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.ref_default <{hierarchical_name = "ref_default", is_uninstantiated = false, name = "ref_default", node_id = 3 : i64, referenced_path = "ref_default", referenced_symbol = @s0.ref_default}> {
      talos.sv.symbol.instance_body @s4.ref_default <{hierarchical_name = "ref_default", name = "ref_default", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "ref_default", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "ref_default.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.type.covergroup_type @s6.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 2 : i32, has_coverage_event = false, hierarchical_name = "ref_default.cg", name = "cg", node_id = 7 : i64, sample_formal_count = 1 : i64, sample_formals = [@s1.$root::@s3.ref_default::@s4.ref_default::@s6.cg::@s7.live], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> {
          talos.sv.symbol.formal_argument @s7.live <{direction = 3 : i32, hierarchical_name = "ref_default.cg::live", is_coverage_sample_formal, name = "live", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "ref_default.value", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.covergroup_body @s8 <{hierarchical_name = "ref_default.cg", node_id = 9 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.subroutine @s21.sample <{hierarchical_name = "ref_default.cg.sample", is_builtin, name = "sample", node_id = 31 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 32 : i64}> {
              }
              talos.sv.symbol.formal_argument @s22.live <{direction = 3 : i32, hierarchical_name = "ref_default.cg.sample.live", is_coverage_sample_formal, name = "live", node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "ref_default.value", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.symbol.coverpoint @s23.cp <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "ref_default.cg.cp", name = "cp", node_id = 34 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "ref_default.cg::live", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s6.cg::@s7.live, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s34.cov <{hierarchical_name = "ref_default.cov", lifetime = 1 : i32, name = "cov", node_id = 55 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> {
        }
        talos.sv.symbol.procedural_block @s35 <{hierarchical_name = "ref_default", node_id = 56 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 57 : i64}> {
            talos.sv.statement.list <{node_id = 58 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 59 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 60 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "ref_default.cov", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s34.cov, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 62 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sample", constraint_restrictions = [], defaulted_arguments = array<i64: 1>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 64 : i64, referenced_path = "ref_default.cg.sample", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s6.cg::@s8::@s21.sample, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "ref_default.cov", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s34.cov, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.ref_default::@s6.cg>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "ref_default.value", referenced_symbol = @s1.$root::@s3.ref_default::@s4.ref_default::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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
