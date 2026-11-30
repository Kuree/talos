// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=LOADS
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=COMPARES
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=SELECTS
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=TO-BITS

module {
  talos.sv.symbol.definition @s0.simulation_array_query_system_functions <{definition_kind = 0 : i32, hierarchical_name = "simulation_array_query_system_functions", name = "simulation_array_query_system_functions", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_array_query_system_functions <{hierarchical_name = "simulation_array_query_system_functions", is_uninstantiated = false, name = "simulation_array_query_system_functions", node_id = 3 : i64, referenced_path = "simulation_array_query_system_functions", referenced_symbol = @s0.simulation_array_query_system_functions}> {
      talos.sv.symbol.instance_body @s4.simulation_array_query_system_functions <{hierarchical_name = "simulation_array_query_system_functions", name = "simulation_array_query_system_functions", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.matrix <{hierarchical_name = "simulation_array_query_system_functions.matrix", lifetime = 1 : i32, name = "matrix", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
        }
        talos.sv.symbol.variable @s6.dimension <{hierarchical_name = "simulation_array_query_system_functions.dimension", lifetime = 1 : i32, name = "dimension", node_id = 6 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
        }
        talos.sv.symbol.variable @s7.result <{hierarchical_name = "simulation_array_query_system_functions.result", lifetime = 1 : i32, name = "result", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s64.text <{hierarchical_name = "simulation_array_query_system_functions.text", lifetime = 1 : i32, name = "text", node_id = 64 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.variable @s71.texts <{hierarchical_name = "simulation_array_query_system_functions.texts", lifetime = 1 : i32, name = "texts", node_id = 71 : i64, semantic_type = !talos.queue<!talos.string, 0>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "simulation_array_query_system_functions", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$dimensions", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$unpacked_dimensions", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$left", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 27 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$right", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 33 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "simulation_array_query_system_functions.dimension", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s6.dimension, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$low", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 40 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "simulation_array_query_system_functions.dimension", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s6.dimension, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$high", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 47 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "simulation_array_query_system_functions.dimension", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s6.dimension, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$increment", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "simulation_array_query_system_functions.dimension", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s6.dimension, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 57 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$size", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 61 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "simulation_array_query_system_functions.matrix", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s5.matrix, semantic_type = !talos.ranged_unpacked_array<7 : 5 x !talos.ranged_packed_array<3 : 1 x !talos.ranged_packed_array<2 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "simulation_array_query_system_functions.dimension", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s6.dimension, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 65 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 66 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 68 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$right", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 69 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "simulation_array_query_system_functions.text", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s64.text, semantic_type = !talos.string}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "simulation_array_query_system_functions.result", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s7.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 75 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$right", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 76 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>, subroutine_kind = 0 : i32, system_library_cell = "work.simulation_array_query_system_functions", system_scope_path = "simulation_array_query_system_functions", system_scope_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions}> {
                      talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "simulation_array_query_system_functions.texts", referenced_symbol = @s1.$root::@s3.simulation_array_query_system_functions::@s4.simulation_array_query_system_functions::@s71.texts, semantic_type = !talos.queue<!talos.string, 0>}> {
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
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[DIMENSIONS:.*]] = arith.constant 3 : i32
// CHECK-DAG: %[[UNPACKED:.*]] = arith.constant 1 : i32
// CHECK-DAG: %[[LEFT:.*]] = arith.constant 7 : i32
// CHECK: simulation.ref.store %[[DIMENSIONS]]
// CHECK-NEXT: simulation.ref.store %[[UNPACKED]]
// CHECK-NEXT: simulation.ref.store %[[LEFT]]
// A runtime string uses its current byte length, and an empty string naturally
// produces the required right bound of -1.
// CHECK: %[[STRING_LENGTH:.*]] = simulation.string.length
// CHECK: %[[STRING_RIGHT:.*]] = arith.subi %[[STRING_LENGTH]], {{.*}} : i64
// CHECK: arith.trunci %[[STRING_RIGHT]] : i64 to i32
// The omitted dimension argument queries only dimension 1; a queue of strings
// therefore does not inspect its variable-sized element dimension.
// CHECK: %[[QUEUE_SIZE:.*]] = simulation.container.size
// CHECK: arith.subi %[[QUEUE_SIZE]], {{.*}} : i64
// CHECK-NOT: talos.sv.
// LOADS-COUNT-7: simulation.ref.load
// COMPARES-COUNT-15: simulation.logic.compare case_eq
// SELECTS-COUNT-15: arith.select
// TO-BITS-COUNT-5: simulation.logic.to_bits
