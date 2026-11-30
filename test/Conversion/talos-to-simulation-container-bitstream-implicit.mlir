// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=LOWER

// Runtime behavior is checked in ../Runtime/talos-to-simulation-container-bitstream-implicit.test.

// A same-size element write must wake the implicit process that reads the
// whole container through a bit-stream cast.
// LOWER-DAG: simulation.managed.watch container_size
// LOWER-DAG: simulation.container.export_bitstream
// LOWER: simulation.suspend.any

!byte = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!bytes = !talos.dynarray<!byte>
!packed = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 2 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @source <{hierarchical_name = "top.source",
            lifetime = 1 : i32, name = "source", node_id = 4 : i64,
            semantic_type = !bytes}> {
          talos.sv.expression.new_array <{node_id = 5 : i64, semantic_type = !bytes}> attributes {is_signed = false} {
            talos.sv.expression.integer_literal <{
              constant_value = "3", is_declared_unsized = true, node_id = 6 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> attributes {
              is_signed = true
            } {
            }
          }
        }
        talos.sv.symbol.variable @packed_value <{
            hierarchical_name = "top.packed_value", lifetime = 1 : i32,
            name = "packed_value", node_id = 7 : i64,
            semantic_type = !packed}> {
        }
        talos.sv.symbol.procedural_block @always_comb <{
            hierarchical_name = "top", node_id = 8 : i64,
            procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{
              node_id = 9 : i64}> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 10 : i64, semantic_type = !packed
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 11 : i64,
                referenced_path = "top.packed_value",
                referenced_symbol = @root::@top::@body::@packed_value,
                semantic_type = !packed
              }> attributes {
                is_signed = false
              } {
              }
              talos.sv.expression.conversion <{
                node_id = 12 : i64, semantic_type = !packed
              }> attributes {
                is_implicit = false, is_signed = false
              } {
                talos.sv.expression.named_value <{
                  node_id = 13 : i64,
                  referenced_path = "top.source",
                  referenced_symbol = @root::@top::@body::@source,
                  semantic_type = !bytes
                }> attributes {
                  is_signed = false
                } {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @initial <{
          hierarchical_name = "top", node_id = 14 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 15 : i64}> {
            talos.sv.statement.list <{node_id = 16 : i64}> {
              talos.sv.statement.timed <{node_id = 17 : i64}> {
                talos.sv.timing.delay <{node_id = 18 : i64}> {
                  talos.sv.expression.integer_literal <{
                    constant_value = "1", is_declared_unsized = true, node_id = 19 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                }
                talos.sv.statement.empty <{node_id = 20 : i64}> {
                }
              }
              talos.sv.statement.expression_statement <{
                  node_id = 21 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 22 : i64, semantic_type = !byte
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.element_select <{
                    node_id = 23 : i64,
                    semantic_type = !byte
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 24 : i64,
                      referenced_path = "top.source",
                      referenced_symbol = @root::@top::@body::@source,
                      semantic_type = !bytes
                    }> attributes {
                      is_signed = false
                    } {
                    }
                    talos.sv.expression.integer_literal <{
                      constant_value = "1", is_declared_unsized = true, node_id = 25 : i64,
                      semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                    }> attributes {
                      is_signed = true
                    } {
                    }
                  }
                  talos.sv.expression.integer_literal <{
                    constant_value = "8'h22",
                    node_id = 26 : i64, semantic_type = !byte
                  }> attributes {
                    is_signed = false
                  } {
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 27 : i64}> {
                talos.sv.timing.delay <{node_id = 28 : i64}> {
                  talos.sv.expression.integer_literal <{
                    constant_value = "1", is_declared_unsized = true, node_id = 29 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                }
                talos.sv.statement.empty <{node_id = 30 : i64}> {
                }
              }
              talos.sv.statement.expression_statement <{
                  node_id = 31 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 2 : i64,
                  callee_name = "$display", constraint_restrictions = [],
                  defaulted_arguments = array<i64: 0, 0>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = false, is_super_class = false,
                  is_system_call = true, node_id = 32 : i64,
                  semantic_type = !talos.void, subroutine_kind = 1 : i32,
                  system_library_cell = "work.top", system_scope_path = "top",
                  system_scope_symbol = @root::@top::@body
                }> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{
                    constant_value = "%06h",
                    node_id = 33 : i64,
                    semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.named_value <{
                    node_id = 34 : i64,
                    referenced_path = "top.packed_value",
                    referenced_symbol = @root::@top::@body::@packed_value,
                    semantic_type = !packed
                  }> attributes {
                    is_signed = false
                  } {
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
