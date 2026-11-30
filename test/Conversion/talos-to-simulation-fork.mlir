// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.supported_fork <{definition_kind = 0 : i32, hierarchical_name = "supported_fork", name = "supported_fork", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.supported_fork <{hierarchical_name = "supported_fork", is_uninstantiated = false, name = "supported_fork", node_id = 3 : i64, referenced_path = "supported_fork", referenced_symbol = @s0.supported_fork}> {
      talos.sv.symbol.instance_body @s4.supported_fork <{hierarchical_name = "supported_fork", name = "supported_fork", node_id = 4 : i64}> {
        talos.sv.symbol.statement_block @s5.named_branch <{block_kind = 0 : i32, hierarchical_name = "supported_fork.named_branch", name = "named_branch", node_id = 5 : i64}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "supported_fork", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.list <{node_id = 8 : i64}> {
              talos.sv.statement.block <{block_kind = 2 : i32, node_id = 9 : i64}> {
                talos.sv.statement.list <{node_id = 10 : i64}> {
                  talos.sv.statement.block <{node_id = 11 : i64}> {
                    talos.sv.statement.block <{block_kind = 1 : i32, node_id = 28 : i64}> {
                      talos.sv.statement.list <{node_id = 29 : i64}> {
                        talos.sv.statement.block <{node_id = 30 : i64}> {
                          talos.sv.statement.timed <{node_id = 31 : i64}> {
                            talos.sv.timing.delay <{node_id = 32 : i64}> {
                              talos.sv.expression.integer_literal <{constant_value = "3", node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                              }
                            }
                            talos.sv.statement.empty <{node_id = 34 : i64}> {
                            }
                          }
                        }
                      }
                    }
                    talos.sv.statement.timed <{node_id = 12 : i64}> {
                      talos.sv.timing.delay <{node_id = 13 : i64}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                      talos.sv.statement.empty <{node_id = 15 : i64}> {
                      }
                    }
                  }
                  talos.sv.statement.block <{node_id = 16 : i64}> {
                    talos.sv.statement.timed <{node_id = 17 : i64}> {
                      talos.sv.timing.delay <{node_id = 18 : i64}> {
                        talos.sv.expression.integer_literal <{constant_value = "2", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                      talos.sv.statement.empty <{node_id = 20 : i64}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.block <{block_kind = 1 : i32, node_id = 21 : i64}> {
                talos.sv.statement.list <{node_id = 22 : i64}> {
                }
              }
              talos.sv.statement.block <{block_kind = 3 : i32, node_id = 23 : i64}> {
                talos.sv.statement.block <{block_path = "supported_fork.named_branch", block_symbol = @s1.$root::@s3.supported_fork::@s4.supported_fork::@s5.named_branch, node_id = 24 : i64}> {
                  talos.sv.statement.list <{node_id = 25 : i64}> {
                  }
                }
              }
              talos.sv.statement.wait_fork <{node_id = 26 : i64}> {
              }
              talos.sv.statement.disable_fork <{node_id = 27 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-COUNT-3: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} fork hierarchy "supported_fork.{{.*}}.$fork.
// CHECK: simulation.func private @{{.*}} <{{.*}}entry_kind = 13 : i32
// CHECK: simulation.control.enter
// CHECK: simulation.control.leave
// CHECK: simulation.spawn @
// CHECK: simulation.suspend.join any
// CHECK: simulation.suspend.children
// CHECK: simulation.children.disable
// CHECK-NOT: talos.sv.
