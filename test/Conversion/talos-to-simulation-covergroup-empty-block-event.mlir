// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 19.3: a block event marks the start and the end of the
// execution of a block, task or function, also of one without a statement.
//
// module top;
//   int b;
//   function void f();
//   endfunction
//   task run();
//     begin : inner
//     end
//     fork : none
//     join
//   endtask
//   covergroup cg @@(begin f or end f or begin run.inner or end run.inner
//                    or begin run.none or end run.none);
//     coverpoint b;
//   endgroup
//   cg g;
//   initial begin
//     b = 1;
//     g = new;
//     f();
//     run();
//   end
// endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NEXT: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<begin>, target_id = [[FUNCTION:[0-9]+]] : i64}>
// CHECK-NEXT: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<end>, target_id = [[FUNCTION]] : i64}>
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<begin>, target_id = [[BLOCK:[0-9]+]] : i64}>
// CHECK-NEXT: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<end>, target_id = [[BLOCK]] : i64}>
// CHECK: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<begin>, target_id = [[FORK:[0-9]+]] : i64}>
// CHECK-NEXT: simulation.covergroup.block_event.fire %arg0 <{event_kind = #simulation.block_event_kind<end>, target_id = [[FORK]] : i64}>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s7.run <{default_lifetime = 1 : i32, hierarchical_name = "top.run", name = "run", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 9 : i64}> {
            talos.sv.statement.block <{block_path = "top.run.inner", block_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s8.inner, node_id = 10 : i64}> {
              talos.sv.statement.list <{node_id = 11 : i64}> {
              }
            }
            talos.sv.statement.block <{block_kind = 1 : i32, block_path = "top.run.none", block_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s9.none, node_id = 12 : i64}> {
              talos.sv.statement.list <{node_id = 13 : i64}> {
              }
            }
          }
          talos.sv.symbol.statement_block @s8.inner <{block_kind = 0 : i32, hierarchical_name = "top.run.inner", name = "inner", node_id = 14 : i64}> {
          }
          talos.sv.symbol.statement_block @s9.none <{block_kind = 1 : i32, hierarchical_name = "top.run.none", name = "none", node_id = 15 : i64}> {
          }
        }
        talos.sv.type.covergroup_type @s10.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 3 : i32, has_coverage_event = true, hierarchical_name = "top.cg", name = "cg", node_id = 16 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s10.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.timing.block_event_list <{event_kinds = [0 : i32, 1 : i32, 0 : i32, 1 : i32, 0 : i32, 1 : i32], node_id = 17 : i64}> {
            talos.sv.expression.arbitrary_symbol <{node_id = 18 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
            talos.sv.expression.arbitrary_symbol <{node_id = 19 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
            talos.sv.expression.arbitrary_symbol <{node_id = 20 : i64, referenced_path = "top.run.inner", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s8.inner, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
            talos.sv.expression.arbitrary_symbol <{node_id = 21 : i64, referenced_path = "top.run.inner", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s8.inner, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
            talos.sv.expression.arbitrary_symbol <{node_id = 22 : i64, referenced_path = "top.run.none", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s9.none, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
            talos.sv.expression.arbitrary_symbol <{node_id = 23 : i64, referenced_path = "top.run.none", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.run::@s9.none, semantic_type = !talos.void}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.covergroup_body @s11 <{hierarchical_name = "top.cg", node_id = 24 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.class_property @s12.option <{hierarchical_name = "top.cg.option", is_compiler_generated, name = "option", node_id = 25 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 166, 0, 0, [{name = "name", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "weight", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "at_least", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "auto_bin_max", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "cross_num_print_missing", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "cross_retain_auto_bins", ordinal = 7 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "detect_overlap", ordinal = 8 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "per_instance", ordinal = 9 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "get_inst_coverage", ordinal = 10 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {
            }
            talos.sv.symbol.class_property @s13.type_option <{hierarchical_name = "top.cg.type_option", is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 26 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 132, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "strobe", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "merge_instances", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "distribute_first", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "real_interval", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {
            }
            talos.sv.symbol.subroutine @s14.set_inst_name <{hierarchical_name = "top.cg.set_inst_name", is_builtin, name = "set_inst_name", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 28 : i64}> {
              }
              talos.sv.symbol.formal_argument @s15.name <{direction = 0 : i32, hierarchical_name = "top.cg.set_inst_name.name", name = "name", node_id = 29 : i64, semantic_type = !talos.string}> {
              }
            }
            talos.sv.symbol.subroutine @s16.get_coverage <{hierarchical_name = "top.cg.get_coverage", is_builtin, is_static, name = "get_coverage", node_id = 30 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 31 : i64}> {
              }
              talos.sv.symbol.formal_argument @s17.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_coverage.covered_bins", name = "covered_bins", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.symbol.formal_argument @s18.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_coverage.total_bins", name = "total_bins", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.symbol.subroutine @s19.get_inst_coverage <{hierarchical_name = "top.cg.get_inst_coverage", is_builtin, name = "get_inst_coverage", node_id = 36 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 37 : i64}> {
              }
              talos.sv.symbol.formal_argument @s20.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_inst_coverage.covered_bins", name = "covered_bins", node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.symbol.formal_argument @s21.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_inst_coverage.total_bins", name = "total_bins", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.symbol.subroutine @s22.start <{hierarchical_name = "top.cg.start", is_builtin, name = "start", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 43 : i64}> {
              }
            }
            talos.sv.symbol.subroutine @s23.stop <{hierarchical_name = "top.cg.stop", is_builtin, name = "stop", node_id = 44 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 45 : i64}> {
              }
            }
            talos.sv.symbol.subroutine @s24.sample <{hierarchical_name = "top.cg.sample", is_builtin, name = "sample", node_id = 46 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 47 : i64}> {
              }
            }
            talos.sv.symbol.coverpoint @s25.b <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.b", name = "b", node_id = 48 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 49 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.symbol.class_property @s26.option <{hierarchical_name = "top.cg.b.option", is_compiler_generated, name = "option", node_id = 51 : i64, semantic_type = !talos.source_aggregate<"top.cg.b", false, false, false, false, false, false, 0, 130, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "at_least", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "auto_bin_max", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "detect_overlap", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {
              }
              talos.sv.symbol.class_property @s27.type_option <{hierarchical_name = "top.cg.b.type_option", is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 52 : i64, semantic_type = !talos.source_aggregate<"top.cg.b", false, false, false, false, false, false, 0, 129, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "real_interval", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {
              }
              talos.sv.symbol.subroutine @s28.get_coverage <{hierarchical_name = "top.cg.b.get_coverage", is_builtin, is_static, name = "get_coverage", node_id = 53 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 54 : i64}> {
                }
                talos.sv.symbol.formal_argument @s29.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.b.get_coverage.covered_bins", name = "covered_bins", node_id = 55 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 56 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.symbol.formal_argument @s30.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.b.get_coverage.total_bins", name = "total_bins", node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.symbol.subroutine @s31.get_inst_coverage <{hierarchical_name = "top.cg.b.get_inst_coverage", is_builtin, name = "get_inst_coverage", node_id = 59 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 60 : i64}> {
                }
                talos.sv.symbol.formal_argument @s32.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.b.get_inst_coverage.covered_bins", name = "covered_bins", node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 62 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.symbol.formal_argument @s33.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.b.get_inst_coverage.total_bins", name = "total_bins", node_id = 63 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 64 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.symbol.subroutine @s34.start <{hierarchical_name = "top.cg.b.start", is_builtin, name = "start", node_id = 65 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 66 : i64}> {
                }
              }
              talos.sv.symbol.subroutine @s35.stop <{hierarchical_name = "top.cg.b.stop", is_builtin, name = "stop", node_id = 67 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 68 : i64}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s36.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 69 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s10.cg>}> {
        }
        talos.sv.symbol.procedural_block @s37 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 71 : i64}> {
            talos.sv.statement.list <{node_id = 72 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 73 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 74 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 76 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 77 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s10.cg>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.g, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s10.cg>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 80 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s10.cg>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 82 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 83 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "run", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 84 : i64, referenced_path = "top.run", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.run, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

