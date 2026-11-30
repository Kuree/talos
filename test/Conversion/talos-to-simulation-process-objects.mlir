// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.process_front <{
    definition_kind = 0 : i32, hierarchical_name = "process_front",
    name = "process_front", node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.process_front <{
      hierarchical_name = "process_front", is_uninstantiated = false,
      name = "process_front", node_id = 3 : i64,
      referenced_path = "process_front", referenced_symbol = @s0.process_front
    }> {
      talos.sv.symbol.instance_body @s4.process_front <{
        hierarchical_name = "process_front", name = "process_front",
        node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.p <{
          hierarchical_name = "process_front.p", lifetime = 1 : i32,
          name = "p", node_id = 5 : i64,
          semantic_type = !talos.class_handle<@s7.std::@s6.process>
        }> {
        }
        talos.sv.symbol.variable @s8.st <{
          hierarchical_name = "process_front.st", lifetime = 1 : i32,
          name = "st", node_id = 6 : i64,
          semantic_type = !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>
        }> {
        }
        talos.sv.symbol.variable @s9.is_null <{
          hierarchical_name = "process_front.is_null", lifetime = 1 : i32,
          name = "is_null", node_id = 7 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
        }> {
        }
        talos.sv.symbol.procedural_block @s10 <{
          hierarchical_name = "process_front", node_id = 8 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 100 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 101 : i64,
                  semantic_type = !talos.class_handle<@s7.std::@s6.process>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 102 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.conversion <{
                    node_id = 103 : i64,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.null_literal <{
                      node_id = 104 : i64,
                      semantic_type = !talos.null
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 12 : i64,
                  semantic_type = !talos.class_handle<@s7.std::@s6.process>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 13 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.call <{
                    argument_count = 0 : i64, callee_name = "self",
                    constraint_restrictions = [], defaulted_arguments = array<i64>,
                    has_inline_constraints = false,
                    has_iterator_expression = false,
                    has_output_arguments = false, has_this_class = false, is_super_class = false,
                    is_system_call = false, node_id = 14 : i64,
                    referenced_path = "std::process::self",
                    referenced_symbol = @s7.std::@s6.process::@s17.self,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>,
                    subroutine_kind = 0 : i32
                  }> attributes {
                    is_signed = false
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 16 : i64,
                  semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 17 : i64,
                    referenced_path = "process_front.is_null",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s9.is_null,
                    semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.binary_op <{
                    node_id = 18 : i64,
                    operator_kind = 9 : i32,
                    semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 19 : i64,
                      referenced_path = "process_front.p",
                      referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                      semantic_type = !talos.class_handle<@s7.std::@s6.process>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                    talos.sv.expression.null_literal <{
                      node_id = 20 : i64,
                      semantic_type = !talos.null
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 22 : i64,
                  semantic_type = !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>
                }> attributes {
                  is_signed = true
                } {
                  talos.sv.expression.named_value <{
                    node_id = 23 : i64,
                    referenced_path = "process_front.st",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s8.st,
                    semantic_type = !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                  talos.sv.expression.call <{
                    argument_count = 0 : i64, callee_name = "status",
                    constraint_restrictions = [], defaulted_arguments = array<i64>,
                    has_inline_constraints = false,
                    has_iterator_expression = false,
                    has_output_arguments = false, has_this_class = true, is_super_class = false,
                    is_system_call = false, node_id = 24 : i64,
                    referenced_path = "std::process::status",
                    referenced_symbol = @s7.std::@s6.process::@s18.status,
                    semantic_type = !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>,
                    subroutine_kind = 0 : i32
                  }> attributes {
                    is_signed = true
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 25 : i64,
                      referenced_path = "process_front.p",
                      referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                      semantic_type = !talos.class_handle<@s7.std::@s6.process>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 1000 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 2 : i64, callee_name = "srandom",
                  constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>,
                  has_inline_constraints = false, has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 1001 : i64,
                  referenced_path = "std::process::srandom",
                  referenced_symbol = @s7.std::@s6.process::@s23.srandom,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 1002 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.integer_literal <{
                    constant_value = "-1", is_declared_unsized = true, node_id = 1003 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 1004 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 2 : i64, callee_name = "set_randstate",
                  constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>,
                  has_inline_constraints = false, has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 1005 : i64,
                  referenced_path = "std::process::set_randstate",
                  referenced_symbol = @s7.std::@s6.process::@s24.set_randstate,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 1006 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.call <{
                    argument_count = 1 : i64, callee_name = "get_randstate",
                    constraint_restrictions = [], defaulted_arguments = array<i64: 0>,
                    has_inline_constraints = false, has_iterator_expression = false,
                    has_output_arguments = false, has_this_class = true, is_super_class = false,
                    is_system_call = false, node_id = 1007 : i64,
                    referenced_path = "std::process::get_randstate",
                    referenced_symbol = @s7.std::@s6.process::@s25.get_randstate,
                    semantic_type = !talos.string, subroutine_kind = 0 : i32
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 1008 : i64,
                      referenced_path = "process_front.p",
                      referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                      semantic_type = !talos.class_handle<@s7.std::@s6.process>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 0 : i64, callee_name = "await",
                  constraint_restrictions = [], defaulted_arguments = array<i64>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 27 : i64,
                  referenced_path = "std::process::await",
                  referenced_symbol = @s7.std::@s6.process::@s20.await,
                  semantic_type = !talos.void, subroutine_kind = 1 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 28 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 0 : i64, callee_name = "resume",
                  constraint_restrictions = [], defaulted_arguments = array<i64>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 30 : i64,
                  referenced_path = "std::process::resume",
                  referenced_symbol = @s7.std::@s6.process::@s22.resume,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 31 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 0 : i64, callee_name = "suspend",
                  constraint_restrictions = [], defaulted_arguments = array<i64>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 33 : i64,
                  referenced_path = "std::process::suspend",
                  referenced_symbol = @s7.std::@s6.process::@s21.suspend,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 34 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 0 : i64, callee_name = "kill",
                  constraint_restrictions = [], defaulted_arguments = array<i64>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = true, is_super_class = false,
                  is_system_call = false, node_id = 36 : i64,
                  referenced_path = "std::process::kill",
                  referenced_symbol = @s7.std::@s6.process::@s19.kill,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 37 : i64,
                    referenced_path = "process_front.p",
                    referenced_symbol = @s1.$root::@s3.process_front::@s4.process_front::@s5.p,
                    semantic_type = !talos.class_handle<@s7.std::@s6.process>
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
  talos.sv.symbol.package @s7.std <{
    hierarchical_name = "std", name = "std", node_id = 38 : i64
  }> {
    talos.sv.type.class_type @s6.process <{
      bitstream_width = 0 : i64, declared_interfaces = [],
      generic_parameter_paths = [], generic_parameter_symbols = [],
      has_base_constructor_call = false, has_cycles = false,
      hierarchical_name = "std::process", implemented_interfaces = [],
      is_abstract = true, is_final = true, is_interface = false,
      is_uninstantiated = false, name = "process", node_id = 39 : i64,
      semantic_type = !talos.class_handle<@s7.std::@s6.process>
    }> {
      talos.sv.symbol.subroutine @s17.self <{
        hierarchical_name = "std::process::self", is_builtin, is_static,
        name = "self", node_id = 40 : i64,
        semantic_type = !talos.subroutine<() -> !talos.class_handle<@s7.std::@s6.process>, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 41 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s18.status <{
        hierarchical_name = "std::process::status", is_builtin,
        name = "status", node_id = 42 : i64,
        semantic_type = !talos.subroutine<() -> !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 43 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s19.kill <{
        hierarchical_name = "std::process::kill", is_builtin, name = "kill",
        node_id = 44 : i64,
        semantic_type = !talos.subroutine<() -> !talos.void, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 45 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s20.await <{
        hierarchical_name = "std::process::await", is_builtin,
        name = "await", node_id = 46 : i64,
        semantic_type = !talos.subroutine<() -> (), true>,
        subroutine_kind = 1 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 47 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s21.suspend <{
        hierarchical_name = "std::process::suspend", is_builtin,
        name = "suspend", node_id = 48 : i64,
        semantic_type = !talos.subroutine<() -> !talos.void, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 49 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s22.resume <{
        hierarchical_name = "std::process::resume", is_builtin,
        name = "resume", node_id = 50 : i64,
        semantic_type = !talos.subroutine<() -> !talos.void, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 51 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s23.srandom <{
        hierarchical_name = "std::process::srandom", is_builtin,
        name = "srandom", node_id = 1009 : i64,
        semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.formal_argument @s26.seed <{
          direction = 0 : i32, hierarchical_name = "std::process::srandom.seed",
          name = "seed", node_id = 1010 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
        talos.sv.statement.list <{node_id = 1011 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s24.set_randstate <{
        hierarchical_name = "std::process::set_randstate", is_builtin,
        name = "set_randstate", node_id = 1012 : i64,
        semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.formal_argument @s27.state <{
          direction = 0 : i32,
          hierarchical_name = "std::process::set_randstate.state",
          name = "state", node_id = 1013 : i64,
          semantic_type = !talos.string
        }> {
        }
        talos.sv.statement.list <{node_id = 1014 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s25.get_randstate <{
        hierarchical_name = "std::process::get_randstate", is_builtin,
        name = "get_randstate", node_id = 1015 : i64,
        semantic_type = !talos.subroutine<() -> !talos.string, false>,
        subroutine_kind = 0 : i32
      }> attributes {
        time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.list <{node_id = 1016 : i64}> {
        }
      }
    }
  }
}

// The standard process class is an opaque scheduler token, never a managed
// class descriptor. Its default initialization and equality use typed process
// operations, while every standard method maps to the matching control op.
// CHECK: simulation.storage.decl {{.*}} : !simulation.process design hierarchy "process_front.p"
// CHECK-LABEL: simulation.func private @unit_0(
// The signed int seed -1 is zero-extended to 0xffffffff. Constant folding
// pins the canonical two-step PCG state and default increment, so explicit
// seeding is independent of the process's ancestry-derived stream.
// CHECK: %[[SEEDED_STATE:.*]] = arith.constant 1030331529624350213 : i64
// CHECK: %[[DEFAULT_INCREMENT:.*]] = arith.constant 1442695040888963407 : i64
// CHECK: %[[NULL:.*]] = simulation.process.null
// CHECK: simulation.ref.store %[[NULL]] to {{.*}} : !simulation.process
// CHECK: %[[CURRENT:.*]] = simulation.process.current
// CHECK: simulation.ref.store %[[CURRENT]] to {{.*}} : !simulation.process
// CHECK: %[[PROCESS0:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: %[[EQUAL:.*]] = simulation.process.equal %[[PROCESS0]], %[[NULL]]
// CHECK: %[[PROCESS1:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: %[[STATUS:.*]] = simulation.process.status %[[PROCESS1]]
// CHECK: simulation.ref.store %[[STATUS]] to {{.*}} : i32
// CHECK: %[[PROCESS_SEED:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: simulation.process.set_random_state %[[PROCESS_SEED]], %[[SEEDED_STATE]], %[[DEFAULT_INCREMENT]]
// CHECK: %[[RNG_STATE:.*]], %[[RNG_INCREMENT:.*]] = simulation.process.random_state %[[PROCESS_SEED]]
// CHECK: %[[STATE_TEXT:.*]] = simulation.string.format_integer %[[RNG_STATE]] radix = <hex> signed = false
// CHECK: %[[SEPARATOR:.*]] = simulation.string.literal ":"
// CHECK: %[[INCREMENT_TEXT:.*]] = simulation.string.format_integer %[[RNG_INCREMENT]] radix = <hex> signed = false
// CHECK: %[[SNAPSHOT:.*]] = simulation.string.concat %[[STATE_TEXT]], %[[SEPARATOR]], %[[INCREMENT_TEXT]]
// CHECK: simulation.string.scan_field %[[SNAPSHOT]]
// CHECK: simulation.string.scan_field %[[SNAPSHOT]]
// CHECK: %[[SELECTED_STATE:.*]] = arith.select {{.*}}, {{.*}}, %[[RNG_STATE]]
// CHECK: %[[SELECTED_INCREMENT:.*]] = arith.select {{.*}}, {{.*}}, %[[RNG_INCREMENT]]
// CHECK: simulation.process.set_random_state %[[PROCESS_SEED]], %[[SELECTED_STATE]], %[[SELECTED_INCREMENT]]
// CHECK: simulation.suspend.await %[[PROCESS_SEED]] to ^[[AWAIT:bb[0-9]+]]
// CHECK: ^[[AWAIT]]:
// CHECK: %[[PROCESS3:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: simulation.process.control resume %[[PROCESS3]] to ^[[RESUME:bb[0-9]+]]
// CHECK: ^[[RESUME]]:
// CHECK: %[[PROCESS4:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: simulation.process.control suspend %[[PROCESS4]] to ^[[SUSPEND:bb[0-9]+]]
// CHECK: ^[[SUSPEND]]:
// CHECK: %[[PROCESS5:.*]] = simulation.ref.load {{.*}} : {{.*}} -> !simulation.process
// CHECK: simulation.process.control kill %[[PROCESS5]] to ^[[KILL:bb[0-9]+]]
// CHECK: ^[[KILL]]:
// CHECK: simulation.return
