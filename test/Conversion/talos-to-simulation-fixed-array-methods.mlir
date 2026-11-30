// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --verify-each --mlir-print-op-generic > /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | talos-opt --emit-bytecode -o /dev/null

// IEEE 1800-2017 7.12.1 and 7.12.3 define reductions and locator
// methods for every unpacked array.  A fixed array is traversed from its
// left bound, so find_index on [4:0] reports 4, 3, ..., 0.
module {
  talos.sv.symbol.definition @s0.fixed_array_methods <{
    definition_kind = 0 : i32,
    hierarchical_name = "fixed_array_methods",
    name = "fixed_array_methods",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit",
      node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.fixed_array_methods <{
      hierarchical_name = "fixed_array_methods",
      is_uninstantiated = false,
      name = "fixed_array_methods",
      node_id = 3 : i64,
      referenced_path = "fixed_array_methods",
      referenced_symbol = @s0.fixed_array_methods
    }> {
      talos.sv.symbol.instance_body @s4.fixed_array_methods <{
        hierarchical_name = "fixed_array_methods",
        name = "fixed_array_methods",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.runtime <{
          hierarchical_name = "fixed_array_methods.runtime",
          lifetime = 1 : i32,
          name = "runtime",
          node_id = 5 : i64,
          semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
        }> {
        }
        talos.sv.symbol.parameter @s6.CONSTANTS <{
          constant_value = "[3,9,-1,9,2]",
          hierarchical_name = "fixed_array_methods.CONSTANTS",
          name = "CONSTANTS",
          node_id = 6 : i64,
          semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
        }> {
        }
        talos.sv.symbol.variable @s7.runtime_max <{
          hierarchical_name = "fixed_array_methods.runtime_max",
          lifetime = 1 : i32,
          name = "runtime_max",
          node_id = 7 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.variable @s8.indices <{
          hierarchical_name = "fixed_array_methods.indices",
          lifetime = 1 : i32,
          name = "indices",
          node_id = 8 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.variable @s9.constant_max <{
          hierarchical_name = "fixed_array_methods.constant_max",
          lifetime = 1 : i32,
          name = "constant_max",
          node_id = 9 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.variable @s10.constant_sum <{
          hierarchical_name = "fixed_array_methods.constant_sum",
          lifetime = 1 : i32,
          name = "constant_sum",
          node_id = 10 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
        talos.sv.symbol.procedural_block @s11 <{
          hierarchical_name = "fixed_array_methods",
          node_id = 11 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{
                assignment_kind = 0 : i32,
                node_id = 14 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 15 : i64,
                  referenced_path = "fixed_array_methods.runtime_max",
                  referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s7.runtime_max,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> {
                }
                talos.sv.expression.call <{
                  argument_count = 1 : i64,
                  callee_name = "max",
                  constraint_restrictions = [],
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false,
                  has_this_class = false,
                  is_super_class = false,
                  is_system_call = true,
                  node_id = 16 : i64,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>,
                  subroutine_kind = 0 : i32,
                  system_library_cell = "work.fixed_array_methods",
                  system_scope_path = "fixed_array_methods",
                  system_scope_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods
                }> {
                  talos.sv.expression.named_value <{
                    node_id = 17 : i64,
                    referenced_path = "fixed_array_methods.runtime",
                    referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s5.runtime,
                    semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
                  }> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.assignment <{
                assignment_kind = 0 : i32,
                node_id = 19 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 20 : i64,
                  referenced_path = "fixed_array_methods.indices",
                  referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s8.indices,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> {
                }
                talos.sv.expression.call <{
                  argument_count = 1 : i64,
                  callee_name = "find_index",
                  constraint_restrictions = [],
                  has_inline_constraints = false,
                  has_iterator_expression = true,
                  has_output_arguments = false,
                  has_this_class = false,
                  is_super_class = false,
                  is_system_call = true,
                  iterator_variable_path = "fixed_array_methods.item",
                  iterator_variable_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s29.item,
                  node_id = 21 : i64,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>,
                  subroutine_kind = 0 : i32,
                  system_library_cell = "work.fixed_array_methods",
                  system_scope_path = "fixed_array_methods",
                  system_scope_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods
                }> {
                  talos.sv.expression.binary_op <{
                    node_id = 22 : i64,
                    operator_kind = 14 : i32,
                    semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 23 : i64,
                      referenced_path = "fixed_array_methods.item",
                      referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s29.item,
                      semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                    }> attributes {
                      is_signed = true
                    } {
                    }
                    talos.sv.expression.integer_literal <{
                      constant_value = "0",
                      node_id = 24 : i64,
                      semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                    }> attributes {
                      is_signed = true
                    } {
                    }
                  }
                  talos.sv.expression.named_value <{
                    node_id = 25 : i64,
                    referenced_path = "fixed_array_methods.runtime",
                    referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s5.runtime,
                    semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
                  }> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.assignment <{
                assignment_kind = 0 : i32,
                node_id = 31 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 32 : i64,
                  referenced_path = "fixed_array_methods.constant_max",
                  referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s9.constant_max,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> {
                }
                talos.sv.expression.call <{
                  argument_count = 1 : i64,
                  callee_name = "max",
                  constraint_restrictions = [],
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false,
                  has_this_class = false,
                  is_super_class = false,
                  is_system_call = true,
                  node_id = 33 : i64,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>,
                  subroutine_kind = 0 : i32,
                  system_library_cell = "work.fixed_array_methods",
                  system_scope_path = "fixed_array_methods",
                  system_scope_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods
                }> {
                  talos.sv.expression.named_value <{
                    node_id = 34 : i64,
                    referenced_path = "fixed_array_methods.CONSTANTS",
                    referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s6.CONSTANTS,
                    semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
                  }> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
              talos.sv.expression.assignment <{
                assignment_kind = 0 : i32,
                node_id = 36 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {
                talos.sv.expression.named_value <{
                  node_id = 37 : i64,
                  referenced_path = "fixed_array_methods.constant_sum",
                  referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s10.constant_sum,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {
                }
                talos.sv.expression.call <{
                  argument_count = 1 : i64,
                  callee_name = "sum",
                  constraint_restrictions = [],
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false,
                  has_this_class = false,
                  is_super_class = false,
                  is_system_call = true,
                  node_id = 38 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
                  subroutine_kind = 0 : i32,
                  system_library_cell = "work.fixed_array_methods",
                  system_scope_path = "fixed_array_methods",
                  system_scope_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods
                }> attributes {
                  is_signed = true
                } {
                  talos.sv.expression.named_value <{
                    node_id = 39 : i64,
                    referenced_path = "fixed_array_methods.CONSTANTS",
                    referenced_symbol = @s1.$root::@s3.fixed_array_methods::@s4.fixed_array_methods::@s6.CONSTANTS,
                    semantic_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>
                  }> {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.iterator @s29.item <{
          array_type = !talos.ranged_unpacked_array<4 : 0 x !talos.integral<32, true, false, 31 : 0, int>>,
          hierarchical_name = "fixed_array_methods.item",
          index_method_name = "index",
          is_const,
          name = "item",
          node_id = 29 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
      }
    }
  }
}

// Runtime max is unrolled through fixed aggregate positions and compares signed
// int elements.  No container-size loop is needed for the fixed extent.
// CHECK: simulation.ref.subelement {{.*}}{{\[\[0\]\]}}
// CHECK: simulation.ref.subelement {{.*}}{{\[\[4\]\]}}
// CHECK-COUNT-4: arith.maxsi

// find_index keeps a loop, dynamically extracts by the declared [4:0] index,
// and writes that source index to the result queue.
// CHECK: %[[LEFT:.*]] = arith.constant {{.*}}4 : i64
// CHECK: %[[SOURCE_INDEX:.*]] = arith.subi %[[LEFT]], %{{.*}} : i64
// CHECK: simulation.array.extract_dynamic {{.*}}[%[[SOURCE_INDEX]]]
// CHECK: %[[INDEX_I32:.*]] = arith.trunci %[[SOURCE_INDEX]] : i64 to i32
// CHECK: simulation.container.write {{.*}}, {{.*}}, %[[INDEX_I32]]

// The lowering emits aggregate.extract + arith SSA for fixed constants.  The
// dialect canonicalizer and arith folders, not array-method lowering, reduce
// max and sum to their values.
// CHECK: %[[NINE:.*]] = arith.constant {{.*}}9 : i32
// CHECK: simulation.container.write {{.*}}, {{.*}}, %[[NINE]]
// CHECK: %[[TWENTY_TWO:.*]] = arith.constant {{.*}}22 : i32
// CHECK: simulation.ref.store %[[TWENTY_TWO]]
