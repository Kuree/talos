// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A process handle is a handle like any other. IEEE 1800-2017 12.4 reads a
// condition as a comparison against zero, which for a handle is a comparison
// against the null 9.7 gives it, and 21.2.1.7 renders it as a singular value
// whose null spelling is "null".

module {
  talos.sv.symbol.definition @s0.process_handle_format <{definition_kind = 0 : i32, hierarchical_name = "process_handle_format", name = "process_handle_format", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.process_handle_format <{hierarchical_name = "process_handle_format", is_uninstantiated = false, name = "process_handle_format", node_id = 3 : i64, referenced_path = "process_handle_format", referenced_symbol = @s0.process_handle_format}> {
      talos.sv.symbol.instance_body @s4.process_handle_format <{hierarchical_name = "process_handle_format", name = "process_handle_format", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.p <{hierarchical_name = "process_handle_format.p", lifetime = 1 : i32, name = "p", node_id = 5 : i64, semantic_type = !talos.class_handle<@s7.std::@s6.process>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "process_handle_format", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 8 : i64}> {
              talos.sv.expression.unary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "process_handle_format.p", referenced_symbol = @s1.$root::@s3.process_handle_format::@s4.process_handle_format::@s5.p, semantic_type = !talos.class_handle<@s7.std::@s6.process>}> attributes {is_signed = false} {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.process_handle_format", system_scope_path = "process_handle_format", system_scope_symbol = @s1.$root::@s3.process_handle_format::@s4.process_handle_format}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "p=%p", node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "process_handle_format.p", referenced_symbol = @s1.$root::@s3.process_handle_format::@s4.process_handle_format::@s5.p, semantic_type = !talos.class_handle<@s7.std::@s6.process>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
  talos.sv.symbol.package @s7.std <{hierarchical_name = "std", name = "std", node_id = 15 : i64}> {
    talos.sv.type.class_type @s6.process <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "std::process", implemented_interfaces = [], is_abstract = true, is_final = true, is_interface = false, is_uninstantiated = false, name = "process", node_id = 16 : i64, semantic_type = !talos.class_handle<@s7.std::@s6.process>}> {
      talos.sv.symbol.transparent_member @s9.FINISHED <{hierarchical_name = "std::process::FINISHED", name = "FINISHED", node_id = 17 : i64}> {
      }
      talos.sv.symbol.transparent_member @s10.RUNNING <{hierarchical_name = "std::process::RUNNING", name = "RUNNING", node_id = 18 : i64}> {
      }
      talos.sv.symbol.transparent_member @s11.WAITING <{hierarchical_name = "std::process::WAITING", name = "WAITING", node_id = 19 : i64}> {
      }
      talos.sv.symbol.transparent_member @s12.SUSPENDED <{hierarchical_name = "std::process::SUSPENDED", name = "SUSPENDED", node_id = 20 : i64}> {
      }
      talos.sv.symbol.transparent_member @s13.KILLED <{hierarchical_name = "std::process::KILLED", name = "KILLED", node_id = 21 : i64}> {
      }
      talos.sv.type.type_alias @s14.state <{hierarchical_name = "std::process::state", name = "state", node_id = 22 : i64, semantic_type = !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>}> {
      }
      talos.sv.symbol.subroutine @s15.self <{hierarchical_name = "std::process::self", is_builtin, is_static, name = "self", node_id = 23 : i64, semantic_type = !talos.subroutine<() -> !talos.class_handle<@s7.std::@s6.process>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 24 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s16.status <{hierarchical_name = "std::process::status", is_builtin, name = "status", node_id = 25 : i64, semantic_type = !talos.subroutine<() -> !talos.enum<"std::process", !talos.integral<32, true, false, 31 : 0, int>>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 26 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s17.kill <{hierarchical_name = "std::process::kill", is_builtin, name = "kill", node_id = 27 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 28 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s18.await <{hierarchical_name = "std::process::await", is_builtin, name = "await", node_id = 29 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 30 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s19.suspend <{hierarchical_name = "std::process::suspend", is_builtin, name = "suspend", node_id = 31 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 32 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s20.resume <{hierarchical_name = "std::process::resume", is_builtin, name = "resume", node_id = 33 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 34 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s21.get_randstate <{hierarchical_name = "std::process::get_randstate", is_builtin, name = "get_randstate", node_id = 35 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 36 : i64}> {
        }
      }
      talos.sv.symbol.subroutine @s22.srandom <{hierarchical_name = "std::process::srandom", is_builtin, name = "srandom", node_id = 37 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 38 : i64}> {
        }
        talos.sv.symbol.formal_argument @s23.seed <{direction = 0 : i32, hierarchical_name = "std::process::srandom.seed", name = "seed", node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
      talos.sv.symbol.subroutine @s24.set_randstate <{hierarchical_name = "std::process::set_randstate", is_builtin, name = "set_randstate", node_id = 40 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 41 : i64}> {
        }
        talos.sv.symbol.formal_argument @s25.state <{direction = 0 : i32, hierarchical_name = "std::process::set_randstate.state", name = "state", node_id = 42 : i64, semantic_type = !talos.string}> {
        }
      }
    }
    talos.sv.type.class_type @s26.semaphore <{bitstream_width = 0 : i64, constructor_path = "std::semaphore::new", constructor_symbol = @s7.std::@s26.semaphore::@s27.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "std::semaphore", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "semaphore", node_id = 43 : i64, semantic_type = !talos.class_handle<@s7.std::@s26.semaphore>}> {
      talos.sv.symbol.subroutine @s27.new <{hierarchical_name = "std::semaphore::new", is_builtin, is_constructor, name = "new", node_id = 44 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 45 : i64}> {
        }
        talos.sv.symbol.formal_argument @s28.keyCount <{direction = 0 : i32, hierarchical_name = "std::semaphore::new.keyCount", name = "keyCount", node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
      }
      talos.sv.symbol.subroutine @s29.put <{hierarchical_name = "std::semaphore::put", is_builtin, name = "put", node_id = 48 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 49 : i64}> {
        }
        talos.sv.symbol.formal_argument @s30.keyCount <{direction = 0 : i32, hierarchical_name = "std::semaphore::put.keyCount", name = "keyCount", node_id = 50 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
      }
      talos.sv.symbol.subroutine @s31.get <{hierarchical_name = "std::semaphore::get", is_builtin, name = "get", node_id = 52 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 53 : i64}> {
        }
        talos.sv.symbol.formal_argument @s32.keyCount <{direction = 0 : i32, hierarchical_name = "std::semaphore::get.keyCount", name = "keyCount", node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 55 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
      }
      talos.sv.symbol.subroutine @s33.try_get <{hierarchical_name = "std::semaphore::try_get", is_builtin, name = "try_get", node_id = 56 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.list <{node_id = 57 : i64}> {
        }
        talos.sv.symbol.formal_argument @s34.keyCount <{direction = 0 : i32, hierarchical_name = "std::semaphore::try_get.keyCount", name = "keyCount", node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 59 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
      }
    }
    talos.sv.symbol.generic_class_def @s35.mailbox <{hierarchical_name = "std::mailbox", is_interface = false, name = "mailbox", node_id = 60 : i64, specialization_count = 0 : i64}> {
    }
    talos.sv.symbol.subroutine @s36.randomize <{hierarchical_name = "std::randomize", is_builtin, is_randomize, name = "randomize", node_id = 61 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.statement.list <{node_id = 62 : i64}> {
      }
    }
    talos.sv.symbol.generic_class_def @s37.weak_reference <{hierarchical_name = "std::weak_reference", is_interface = false, name = "weak_reference", node_id = 63 : i64, specialization_count = 0 : i64}> {
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[NULL:.*]] = simulation.process.null
// CHECK: simulation.process.equal %{{.*}}, %[[NULL]]
// The handle reaches the output list as a handle, not as a packed value.
// CHECK: simulation.display
// CHECK-SAME: flags = [0, 512]
// CHECK-SAME: !simulation.bytes, !simulation.process
