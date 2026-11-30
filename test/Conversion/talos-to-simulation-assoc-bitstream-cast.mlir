// RUN: talos-opt %s --split-input-file --verify-diagnostics \
// RUN:   '--lower-talos-to-sim=opt-level=0' | FileCheck %s

!values = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<8, false, true, 7 : 0, logic>, false>
!packed = !talos.integral<24, false, true, 23 : 0, logic>

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 2 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top",
          name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @source <{hierarchical_name = "top.source",
            lifetime = 1 : i32, name = "source", node_id = 4 : i64,
            semantic_type = !values}> {}
        talos.sv.symbol.variable @result <{hierarchical_name = "top.result",
            lifetime = 1 : i32, name = "result", node_id = 5 : i64,
            semantic_type = !packed}> {
          talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !packed}> attributes {is_implicit = false, is_signed = false} {
            talos.sv.expression.named_value <{
              node_id = 7 : i64, referenced_path = "top.source",
              referenced_symbol = @root::@top::@body::@source,
              semantic_type = !values
            }> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.variable @streamed <{
            hierarchical_name = "top.streamed", lifetime = 1 : i32,
            name = "streamed", node_id = 8 : i64,
            semantic_type = !packed}> {
          talos.sv.expression.streaming <{
            bitstream_width = 0 : i64, is_fixed_size = false, node_id = 18 : i64,
            semantic_type = !talos.void, slice_size = 0 : i64,
            stream_count = 1 : i64, stream_with_flags = array<i64: 0>
          }> attributes {
            is_signed = false
          } {
            talos.sv.expression.named_value <{
              node_id = 19 : i64, referenced_path = "top.source",
              referenced_symbol = @root::@top::@body::@source,
              semantic_type = !values
            }> attributes {is_signed = false} {}
          }
        }
      }
    }
  }
}

// IEEE 1800-2023 6.24.3: a dynamic source requires an exact runtime size.
// CHECK-DAG: %[[SOURCE:.*]] = simulation.ref.load
// CHECK-DAG: %[[THREE:.*]] = arith.constant 3 : i64
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[SOURCE]]
// CHECK: %[[MATCH:.*]] = arith.cmpi eq, %[[SIZE]], %[[THREE]] : i64
// CHECK: cf.cond_br %[[MATCH]], ^[[ACCEPT:.*]], ^[[REJECT:.*]]
// CHECK: ^[[ACCEPT]]:
// CHECK: simulation.container.export_bitstream %[[SOURCE]]
// CHECK: ^[[REJECT]]:
// CHECK: bit-stream cast source and destination widths differ
// IEEE 1800-2023 11.4.14 streams typed associative values in sorted-key order.
// CHECK: simulation.assoc.traverse
// CHECK: simulation.assoc.read

// -----

!wild = !talos.assoc<!talos.untyped, !talos.integral<8, true, false, 7 : 0, byte>, true>
!packed = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>

module {
  talos.sv.symbol.definition @wild_def <{definition_kind = 0 : i32,
      hierarchical_name = "wild", name = "wild", node_id = 20 : i64
  }> {}
  talos.sv.symbol.root @wild_root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 21 : i64}> {
    talos.sv.symbol.instance @wild <{hierarchical_name = "wild",
        is_uninstantiated = false, name = "wild", node_id = 22 : i64,
        referenced_path = "wild", referenced_symbol = @wild_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "wild",
          name = "wild", node_id = 23 : i64}> {
        talos.sv.symbol.variable @source <{hierarchical_name = "wild.source",
            lifetime = 1 : i32, name = "source", node_id = 24 : i64,
            semantic_type = !wild}> {}
        talos.sv.symbol.variable @result <{hierarchical_name = "wild.result",
            lifetime = 1 : i32, name = "result", node_id = 25 : i64,
            semantic_type = !packed}> {}
        talos.sv.symbol.procedural_block @initial <{
          hierarchical_name = "wild", node_id = 26 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 27 : i64}> {
            talos.sv.statement.list <{node_id = 28 : i64}> {
              talos.sv.statement.expression_statement <{
                  node_id = 29 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 30 : i64,
                  semantic_type = !talos.integral<8, true, false, 7 : 0, byte>
                }> attributes {
                  is_signed = true
                } {
                  talos.sv.expression.element_select <{
                    node_id = 31 : i64,
                    semantic_type = !talos.integral<8, true, false, 7 : 0, byte>
                  }> attributes {
                    is_signed = true
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 32 : i64,
                      referenced_path = "wild.source",
                      referenced_symbol = @wild_root::@wild::@body::@source,
                      semantic_type = !wild
                    }> attributes {
                      is_signed = false
                    } {}
                    talos.sv.expression.integer_literal <{
                      constant_value = "16'sd256",
                      node_id = 33 : i64,
                      semantic_type = !talos.integral<16, true, false, 15 : 0, shortint>
                    }> attributes {
                      is_signed = true
                    } {}
                  }
                  talos.sv.expression.integer_literal <{
                    constant_value = "8'sd17",
                    node_id = 34 : i64,
                    semantic_type = !talos.integral<8, true, false, 7 : 0, byte>
                  }> attributes {
                    is_signed = true
                  } {}
                }
              }
              talos.sv.statement.expression_statement <{
                  node_id = 35 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 36 : i64, semantic_type = !packed
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 37 : i64,
                    referenced_path = "wild.result",
                    referenced_symbol = @wild_root::@wild::@body::@result,
                    semantic_type = !packed
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.conversion <{
                    node_id = 38 : i64, semantic_type = !packed
                  }> attributes {
                    is_implicit = false, is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 39 : i64,
                      referenced_path = "wild.source",
                      referenced_symbol = @wild_root::@wild::@body::@source,
                      semantic_type = !wild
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

// Wildcard indices lower to a boxed integral key; bit-stream export reuses the
// runtime's deterministic key ordering and remains one bulk operation.
// CHECK: simulation.container.create
// CHECK-SAME: bit_width = 16 : i64{{.*}}element_flags = #simulation.element_flags<signed>
// CHECK: simulation.box.pack
// CHECK: simulation.assoc.create {{.*}}key_kind = #simulation.assoc_key_kind<wildcard>
// CHECK: simulation.assoc.write
// CHECK: simulation.container.export_bitstream

// -----

!values = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<8, false, true, 7 : 0, logic>, false>
!packed = !talos.integral<24, false, true, 23 : 0, logic>

module {
  talos.sv.symbol.definition @top_implicit_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 10 : i64
  }> {}
  talos.sv.symbol.root @implicit_root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 11 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 12 : i64,
        referenced_path = "top", referenced_symbol = @top_implicit_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top",
          name = "top", node_id = 13 : i64}> {
        talos.sv.symbol.variable @source <{hierarchical_name = "top.source",
            lifetime = 1 : i32, name = "source", node_id = 14 : i64,
            semantic_type = !values}> {}
        talos.sv.symbol.variable @result <{hierarchical_name = "top.result",
            lifetime = 1 : i32, name = "result", node_id = 15 : i64,
            semantic_type = !packed}> {
          // IEEE 1800-2023 6.24.3 requires an explicit bit-stream cast.
          // expected-error@+1 {{unsupported normalized conversion}}
          talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !packed}> attributes {is_implicit = true, is_signed = false} {
            talos.sv.expression.named_value <{
              node_id = 17 : i64, referenced_path = "top.source",
              referenced_symbol = @implicit_root::@top::@body::@source,
              semantic_type = !values
            }> attributes {is_signed = false} {}
          }
        }
      }
    }
  }
}
