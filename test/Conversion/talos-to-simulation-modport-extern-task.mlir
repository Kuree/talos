// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=match={extern_implementation_count = 2 : i64} set={extern_implementation_count = 0 : i64, extern_implementation_paths = [], extern_implementation_symbols = []}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=ZERO
// RUN: not talos-opt %s '--test-talos-edit-attributes=match={extern_implementation_count = 2 : i64} set={extern_implementation_count = 3 : i64}' '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --check-prefix=METADATA

// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --mlir-print-ir-before=talos-sim-resolve-caller-regions -o /dev/null 2>&1 | FileCheck %s --check-prefix=REGION

// REGION: simulation.func private @{{[^ (]+}}.extern_forkjoin.0(
// REGION-SAME: schedule.inherit_home
// REGION: simulation.func private @{{[^ (]+}}.extern_forkjoin.1(
// REGION-SAME: schedule.inherit_home

// A fork/join extern task statically spawns every provider through the
// ordinary task-call ABI. Output and inout retain completion-only copy-out,
// while ref stays live. A legal zero-provider instance reports a runtime error
// and returns without effect.

module {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.provider <{definition_kind = 0 : i32, hierarchical_name = "provider", name = "provider", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {
  }
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> {
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.x <{hierarchical_name = "top.x", is_uninstantiated = false, name = "x", node_id = 7 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s8.I <{hierarchical_name = "top.x", name = "I", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.x} {
            talos.sv.symbol.method_prototype @s9.work <{extern_implementation_count = 2 : i64, extern_implementation_paths = ["top.q.work", "top.p.work"], extern_implementation_symbols = [@s3.$root::@s6.top::@s25.q::@s26.provider::@s27.work, @s3.$root::@s6.top::@s15.p::@s16.provider::@s17.work], hierarchical_name = "top.x.work", is_fork_join, is_interface_extern, name = "work", node_id = 9 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32, subroutine_path = "top.x.work", subroutine_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work::@s13.work}> {
              talos.sv.symbol.formal_argument @s10.o <{direction = 1 : i32, hierarchical_name = "top.x.work.o", name = "o", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s11.io <{direction = 2 : i32, hierarchical_name = "top.x.work.io", name = "io", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s12.r <{direction = 3 : i32, hierarchical_name = "top.x.work.r", name = "r", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.subroutine @s13.work <{hierarchical_name = "top.x.work", is_interface_extern, name = "work", node_id = 13 : i64, prototype_path = "top.x.work", prototype_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 14 : i64}> {
                }
                talos.sv.symbol.formal_argument @s14.o <{direction = 1 : i32, hierarchical_name = "top.x.work.o", name = "o", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.symbol.formal_argument @s15.io <{direction = 2 : i32, hierarchical_name = "top.x.work.io", name = "io", node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.symbol.formal_argument @s16.r <{direction = 3 : i32, hierarchical_name = "top.x.work.r", name = "r", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s15.p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 18 : i64, referenced_path = "provider", referenced_symbol = @s1.provider}> {
          talos.sv.symbol.instance_body @s16.provider <{hierarchical_name = "top.p", name = "provider", node_id = 19 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.subroutine @s17.work <{hierarchical_name = "top.p.work", name = "work", node_id = 20 : i64, prototype_path = "top.x.work", prototype_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.p.bias", referenced_symbol = @s3.$root::@s6.top::@s15.p::@s16.provider::@s31.pbias, semantic_type = !talos.integral<32, false, true, 31 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.statement.timed <{node_id = 21 : i64}> {
                talos.sv.timing.delay <{node_id = 22 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 24 : i64}> {
                }
              }
              talos.sv.symbol.formal_argument @s18.o <{direction = 1 : i32, hierarchical_name = "top.p.work.o", name = "o", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s19.io <{direction = 2 : i32, hierarchical_name = "top.p.work.io", name = "io", node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s20.r <{direction = 3 : i32, hierarchical_name = "top.p.work.r", name = "r", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
            talos.sv.symbol.net @s31.pbias <{hierarchical_name = "top.p.bias", is_implicit = false, name = "bias", net_kind = 1 : i32, node_id = 54 : i64, semantic_type = !talos.integral<32, false, true, 31 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.instance @s25.q <{hierarchical_name = "top.q", is_uninstantiated = false, name = "q", node_id = 41 : i64, referenced_path = "provider", referenced_symbol = @s1.provider}> {
          talos.sv.symbol.instance_body @s26.provider <{hierarchical_name = "top.q", name = "provider", node_id = 42 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.subroutine @s27.work <{hierarchical_name = "top.q.work", name = "work", node_id = 43 : i64, prototype_path = "top.x.work", prototype_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.q.bias", referenced_symbol = @s3.$root::@s6.top::@s25.q::@s26.provider::@s32.qbias, semantic_type = !talos.integral<32, false, true, 31 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.statement.timed <{node_id = 44 : i64}> {
                talos.sv.timing.delay <{node_id = 45 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 47 : i64}> {
                }
              }
              talos.sv.symbol.formal_argument @s28.o <{direction = 1 : i32, hierarchical_name = "top.q.work.o", name = "o", node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s29.io <{direction = 2 : i32, hierarchical_name = "top.q.work.io", name = "io", node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.symbol.formal_argument @s30.r <{direction = 3 : i32, hierarchical_name = "top.q.work.r", name = "r", node_id = 50 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
            talos.sv.symbol.net @s32.qbias <{hierarchical_name = "top.q.bias", is_implicit = false, name = "bias", net_kind = 1 : i32, node_id = 56 : i64, semantic_type = !talos.integral<32, false, true, 31 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.variable @s21.o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s22.io <{hierarchical_name = "top.io", lifetime = 1 : i32, name = "io", node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s23.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 31 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "work", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 33 : i64, referenced_path = "top.x.work", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work::@s13.work, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.o", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s21.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.empty_argument <{node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.io", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s22.io, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.empty_argument <{node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.r", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s23.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.statement.disable <{is_hierarchical = true, node_id = 51 : i64, target_path = "top.p.work", target_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work::@s13.work}> {
          }
          talos.sv.statement.disable <{is_hierarchical = true, node_id = 52 : i64, target_path = "top.x.work", target_symbol = @s3.$root::@s5.top::@s6.top::@s7.x::@s8.I::@s9.work::@s13.work}> {
          }
        }
      }
    }
  }
}

// CHECK: simulation.func private @[[AGG:unit_[0-9]+]]({{.*}}i32{{.*}}!simulation.ref<i32>{{.*}}i32{{.*}}!simulation.ref<i32>{{.*}}!simulation.ref<i32>
// CHECK-SAME: %[[PCAP:[^:]+]]: !simulation.net<!simulation.logic<32>>
// CHECK-SAME: %[[QCAP:[^:]+]]: !simulation.net<!simulation.logic<32>>
// CHECK-SAME: simulation.control_target_id = [[ACTRL:[0-9]+]]
// CHECK-SAME: simulation.hierarchical_name = "top.x.work"
// CHECK: simulation.spawn @[[B0:[^ (]+]]({{.*}}%[[PCAP]]) :
// The q implementation does not read its interface net, so the branch-local
// capture is pruned while the aggregate ABI still accepts every candidate.
// CHECK-NEXT: simulation.spawn @[[B1:[^ (]+]](%arg0, %arg2, %arg3, %arg4) :
// CHECK-NEXT: simulation.suspend.join all
// CHECK-SAME: processes 2 to
// CHECK: simulation.func private @[[P:unit_[0-9]+]]
// CHECK-SAME: simulation.control_target_id = [[PCTRL:[0-9]+]]
// CHECK-SAME: simulation.hierarchical_name = "top.p.work"
// CHECK: simulation.func private @[[Q:unit_[0-9]+]]
// CHECK-SAME: simulation.hierarchical_name = "top.q.work"
// CHECK: simulation.func private @{{unit_[0-9]+}}
// CHECK: simulation.task.call @[[AGG]]
// CHECK: simulation.control.disable [[PCTRL]]
// CHECK: simulation.control.disable [[ACTRL]]
// CHECK: simulation.func private @[[B0]]({{.*}}%[[B0CAP:[^:]+]]: !simulation.net<!simulation.logic<32>>{{[^)]*}}) <{
// CHECK: %[[B0CTRL:.*]] = simulation.control.enter [[ACTRL]]
// CHECK: simulation.control.boundary %[[B0CTRL]]
// CHECK: simulation.task.call @[[P]]({{.*}}%[[B0CAP]], %{{[^,)]+}}) arguments 7 to
// CHECK: simulation.func private @[[B1]](%arg0: !simulation.context{{.*}}, %arg1: !simulation.ref<i32>{{.*}}, %arg2: i32{{.*}}, %arg3: !simulation.ref<i32>{{.*}}) <{
// CHECK: %[[B1CTRL:.*]] = simulation.control.enter [[ACTRL]]
// CHECK: simulation.control.boundary %[[B1CTRL]]
// CHECK: simulation.task.call @[[Q]](%arg0, %arg1, %arg2, %arg3, %[[B1CTRL]]) arguments 4 to

// ZERO: simulation.func private @{{unit_[0-9]+}}
// ZERO-SAME: simulation.hierarchical_name = "top.x.work"
// ZERO: simulation.bytes.constant "ERROR: interface extern fork/join task has no implementation"
// ZERO-NEXT: simulation.display
// ZERO: simulation.error
// ZERO-NOT: $extern_forkjoin

// METADATA: error: modport-exported interface extern fork/join task has inconsistent implementation metadata
