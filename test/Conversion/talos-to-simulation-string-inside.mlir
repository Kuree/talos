// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {}
    talos.sv.symbol.instance @s3.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 3 : i64, referenced_path = "top",
      referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s4.top <{
        hierarchical_name = "top", name = "top", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.value <{
          hierarchical_name = "top.value", lifetime = 1 : i32,
          name = "value", node_id = 5 : i64,
          semantic_type = !talos.string
        }> {}
        talos.sv.symbol.variable @s6.found <{
          hierarchical_name = "top.found", lifetime = 1 : i32,
          name = "found", node_id = 6 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
        }> {}
        talos.sv.symbol.procedural_block @s7 <{
          hierarchical_name = "top", node_id = 7 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 8 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 9 : i64,
              semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 10 : i64,
                referenced_path = "top.found",
                referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.found,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {}
              talos.sv.expression.conversion <{
                node_id = 11 : i64,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.inside <{
                  item_count = 3 : i64, node_id = 12 : i64,
                  semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 13 : i64,
                    referenced_path = "top.value",
                    referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.conversion <{
                    node_id = 14 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.string_literal <{
                      constant_value = "RO",
                      node_id = 15 : i64,
                      semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                    }> attributes {
                      is_signed = false
                    } {}
                  }
                  talos.sv.expression.conversion <{
                    node_id = 16 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.string_literal <{
                      constant_value = "RC",
                      node_id = 17 : i64,
                      semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                    }> attributes {
                      is_signed = false
                    } {}
                  }
                  talos.sv.expression.value_range <{
                    node_id = 18 : i64,
                    range_kind = 0 : i32, semantic_type = !talos.void
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.conversion <{
                      node_id = 19 : i64,
                      semantic_type = !talos.string
                    }> attributes {
                      is_signed = false
                    } {
                      talos.sv.expression.string_literal <{
                        constant_value = "A", node_id = 20 : i64,
                        semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                      }> attributes {
                        folded_constant = "8'd65",
                        is_signed = false
                      } {}
                    }
                    talos.sv.expression.conversion <{
                      node_id = 21 : i64,
                      semantic_type = !talos.string
                    }> attributes {
                      is_signed = false
                    } {
                      talos.sv.expression.string_literal <{
                        constant_value = "Z", node_id = 22 : i64,
                        semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                      }> attributes {
                        folded_constant = "8'd90",
                        is_signed = false
                      } {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{
            node_id = 23 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 24 : i64,
              semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 25 : i64,
                referenced_path = "top.found",
                referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.found,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {}
              talos.sv.expression.conversion <{
                node_id = 26 : i64,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.inside <{
                  item_count = 2 : i64, node_id = 27 : i64,
                  semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.conversion <{
                    node_id = 28 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.string_literal <{
                      constant_value = "RC",
                      node_id = 29 : i64,
                      semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                    }> attributes {
                      is_signed = false
                    } {}
                  }
                  talos.sv.expression.conversion <{
                    node_id = 30 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.string_literal <{
                      constant_value = "RO",
                      node_id = 31 : i64,
                      semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                    }> attributes {
                      is_signed = false
                    } {}
                  }
                  talos.sv.expression.conversion <{
                    node_id = 32 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.string_literal <{
                      constant_value = "RC",
                      node_id = 33 : i64,
                      semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                    }> attributes {
                      is_signed = false
                    } {}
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

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-DAG: %[[TRUE:.*]] = arith.constant true
// CHECK-DAG: %[[ZERO:.*]] = arith.constant 0 : i32
// CHECK: %[[VALUE:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.string> -> !simulation.string
// CHECK: %[[RO:.*]] = simulation.string.literal "RO"
// CHECK: %[[RO_CMP:.*]] = simulation.string.compare %[[VALUE]], %[[RO]] case_insensitive = false
// CHECK: %[[RO_EQ:.*]] = arith.cmpi eq, %[[RO_CMP]], %[[ZERO]] : i32
// CHECK: %[[RC:.*]] = simulation.string.literal "RC"
// CHECK: %[[RC_CMP:.*]] = simulation.string.compare %[[VALUE]], %[[RC]] case_insensitive = false
// CHECK: %[[RC_EQ:.*]] = arith.cmpi eq, %[[RC_CMP]], %[[ZERO]] : i32
// CHECK: %[[A:.*]] = simulation.string.literal "A"
// CHECK: %[[LOWER_CMP:.*]] = simulation.string.compare %[[VALUE]], %[[A]] case_insensitive = false
// CHECK: %[[ABOVE:.*]] = arith.cmpi sge, %[[LOWER_CMP]], %[[ZERO]] : i32
// CHECK: %[[Z:.*]] = simulation.string.literal "Z"
// CHECK: %[[UPPER_CMP:.*]] = simulation.string.compare %[[VALUE]], %[[Z]] case_insensitive = false
// CHECK: %[[BELOW:.*]] = arith.cmpi sle, %[[UPPER_CMP]], %[[ZERO]] : i32
// CHECK: arith.andi %[[ABOVE]], %[[BELOW]] : i1
// CHECK: simulation.ref.store %{{.*}} to %{{.*}} : i1, !simulation.ref<i1>
// CHECK: simulation.string.literal "RC"
// CHECK: simulation.string.literal "RO"
// CHECK: simulation.string.literal "RC"
// CHECK-NOT: simulation.string.compare
// CHECK: simulation.ref.store %[[TRUE]] to %{{.*}} : i1, !simulation.ref<i1>
// CHECK-NOT: talos.sv.
