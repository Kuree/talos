// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.supported_class_use <{definition_kind = 0 : i32, hierarchical_name = "supported_class_use", name = "supported_class_use", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s30.stream_interface <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "stream_interface", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = true, is_uninstantiated = false, name = "stream_interface", node_id = 1000 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>, this_variable_path = "stream_interface::this", this_variable_symbol = @s1.$root::@s2::@s30.stream_interface::@s31.this}> {
        talos.sv.symbol.variable @s31.this <{hierarchical_name = "stream_interface::this", is_compiler_generated, is_const, name = "this", node_id = 1001 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>}> {
        }
      }
      talos.sv.type.class_type @s33.stream_child <{bitstream_width = 0 : i64, declared_interfaces = [!talos.class_handle<@s1.$root::@s2::@s30.stream_interface>], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "stream_child", implemented_interfaces = [!talos.class_handle<@s1.$root::@s2::@s30.stream_interface>], is_abstract = false, is_final = false, is_interface = true, is_uninstantiated = false, name = "stream_child", node_id = 1004 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s33.stream_child>, this_variable_path = "stream_child::this", this_variable_symbol = @s1.$root::@s2::@s33.stream_child::@s34.this}> {
        talos.sv.symbol.variable @s34.this <{hierarchical_name = "stream_child::this", is_compiler_generated, is_const, name = "this", node_id = 1005 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s33.stream_child>}> {
        }
      }
      talos.sv.type.class_type @s3.supported_object <{bitstream_width = 32 : i64, declared_interfaces = [!talos.class_handle<@s1.$root::@s2::@s33.stream_child>], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "supported_object", implemented_interfaces = [!talos.class_handle<@s1.$root::@s2::@s33.stream_child>, !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "supported_object", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>, this_variable_path = "supported_object::this", this_variable_symbol = @s1.$root::@s2::@s3.supported_object::@s22.this}> {
        talos.sv.symbol.class_property @s4.field <{hierarchical_name = "supported_object::field", name = "field", node_id = 4 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @s36.bits <{hierarchical_name = "supported_object::bits", name = "bits", node_id = 1100 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.class_property @s35.trigger <{hierarchical_name = "supported_object::trigger", name = "trigger", node_id = 1006 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.class_property @s23.static_field <{hierarchical_name = "supported_object::static_field", lifetime = 1 : i32, name = "static_field", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.subroutine @s24.touch <{hierarchical_name = "supported_object::touch", is_static, name = "touch", node_id = 42 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 43 : i64}> {
          }
          talos.sv.symbol.formal_argument @s25.value <{direction = 0 : i32, hierarchical_name = "supported_object::touch.value", name = "value", node_id = 52 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s5.randomize <{hierarchical_name = "supported_object::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s6.pre_randomize <{hierarchical_name = "supported_object::pre_randomize", is_builtin, name = "pre_randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s7.post_randomize <{hierarchical_name = "supported_object::post_randomize", is_builtin, name = "post_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.get_randstate <{hierarchical_name = "supported_object::get_randstate", is_builtin, name = "get_randstate", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.set_randstate <{hierarchical_name = "supported_object::set_randstate", is_builtin, name = "set_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 14 : i64}> {
          }
          talos.sv.symbol.formal_argument @s10.state <{direction = 0 : i32, hierarchical_name = "supported_object::set_randstate.state", name = "state", node_id = 15 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s11.srandom <{hierarchical_name = "supported_object::srandom", is_builtin, name = "srandom", node_id = 16 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
          talos.sv.symbol.formal_argument @s12.seed <{direction = 0 : i32, hierarchical_name = "supported_object::srandom.seed", name = "seed", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s13.rand_mode <{hierarchical_name = "supported_object::rand_mode", is_builtin, name = "rand_mode", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.on_ff <{direction = 0 : i32, hierarchical_name = "supported_object::rand_mode.on_ff", name = "on_ff", node_id = 21 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s15.constraint_mode <{hierarchical_name = "supported_object::constraint_mode", is_builtin, name = "constraint_mode", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 23 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "supported_object::constraint_mode.on_ff", name = "on_ff", node_id = 24 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s22.this <{hierarchical_name = "supported_object::this", is_compiler_generated, is_const, name = "this", node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
        }
      }
    }
    talos.sv.symbol.instance @s17.supported_class_use <{hierarchical_name = "supported_class_use", is_uninstantiated = false, name = "supported_class_use", node_id = 25 : i64, referenced_path = "supported_class_use", referenced_symbol = @s0.supported_class_use}> {
      talos.sv.symbol.instance_body @s18.supported_class_use <{hierarchical_name = "supported_class_use", name = "supported_class_use", node_id = 26 : i64}> {
        talos.sv.symbol.statement_block @s19 <{block_kind = 0 : i32, hierarchical_name = "supported_class_use", node_id = 27 : i64}> {
          talos.sv.symbol.variable @s20.object <{hierarchical_name = "supported_class_use.object", name = "object", node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
            }
          }
          talos.sv.symbol.variable @s32.stream <{hierarchical_name = "supported_class_use.stream", name = "stream", node_id = 1002 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>}> {
          }
        }
        talos.sv.symbol.procedural_block @s21 <{hierarchical_name = "supported_class_use", node_id = 30 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 31 : i64}> {
            talos.sv.statement.list <{node_id = 32 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 33 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 1003 : i64, referenced_path = "supported_class_use.stream", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s32.stream}> {
              }
              talos.sv.statement.expression_statement <{node_id = 1103 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1104 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 1105 : i64, referenced_path = "supported_object::field", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s4.field, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 1110 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                    }
                  }
                  talos.sv.expression.element_select <{node_id = 1106 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                    talos.sv.expression.member_access <{node_id = 1107 : i64, referenced_path = "supported_object::bits", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s36.bits, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 1108 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 1109 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 1111 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1112 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 1113 : i64, referenced_path = "supported_object::field", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s4.field, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 1114 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                    }
                  }
                  talos.sv.expression.range_select <{node_id = 1115 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<5 : 2 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 1116 : i64, referenced_path = "supported_object::bits", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s36.bits, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 1117 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 1118 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 1119 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 1120 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1121 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  talos.sv.expression.range_select <{node_id = 1122 : i64, selection_kind = 1 : i32, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 1123 : i64, referenced_path = "supported_object::bits", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s36.bits, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 1124 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                      }
                    }
                    talos.sv.expression.member_access <{node_id = 1125 : i64, referenced_path = "supported_object::field", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s4.field, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 64 : i64, is_signed = true, packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 1126 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 1127 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "10", node_id = 1128 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "supported_object::field", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s4.field, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 64 : i64, packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "42", node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 46 : i64, referenced_path = "supported_object::static_field", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s23.static_field, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "11", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "touch", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 50 : i64, referenced_path = "supported_object::touch", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s24.touch, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "supported_class_use.object", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s20.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.supported_object>}> {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "13", is_declared_unsized = true, node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "srandom", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 55 : i64, referenced_path = "supported_object::srandom", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s11.srandom, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "supported_class_use.stream", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s32.stream, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>}> {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "123", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "set_randstate", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 59 : i64, referenced_path = "supported_object::set_randstate", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s9.set_randstate, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "supported_class_use.stream", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s32.stream, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>}> {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "get_randstate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 61 : i64, referenced_path = "supported_object::get_randstate", referenced_symbol = @s1.$root::@s2::@s3.supported_object::@s8.get_randstate, semantic_type = !talos.string, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "supported_class_use.stream", referenced_symbol = @s1.$root::@s17.supported_class_use::@s18.supported_class_use::@s19::@s32.stream, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.stream_interface>}> {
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

// CHECK: simulation.class.decl {{.*}}debug_name = "stream_interface"
// CHECK: simulation.class.decl @{{[^ ]*supported_object}} {{.*}}debug_name = "supported_object"
// CHECK: simulation.class.field @[[BITS_FIELD:[^ ]+]] {{.*}} : !simulation.packed_array<7 : 0 x i1> {{.*}}debug_name = "bits"
// CHECK: simulation.class.field {{.*}} : !simulation.event {{.*}}debug_name = "trigger"
// CHECK: simulation.class.field {{.*}}debug_name = "__talos_rng_state"
// CHECK: simulation.class.field {{.*}}debug_name = "__talos_rng_increment"
// CHECK: simulation.storage.decl {{.*}}hierarchy "supported_object::static_field"
// CHECK: simulation.class.alloc
// CHECK-NEXT: {{.*}} = simulation.random.next
// CHECK-NEXT: {{.*}} = simulation.random.next
// CHECK: %[[BITS_REF:.*]] = simulation.class.field_ref {{.*}}[@[[BITS_FIELD]]]
// CHECK-NEXT: %[[BITS:.*]] = simulation.managed.load %[[BITS_REF]]
// CHECK-NEXT: %[[SELECTED:.*]] = simulation.aggregate.extract %[[BITS]][4]
// CHECK: %[[RANGE_BASE:.*]] = simulation.managed.load %[[BITS_REF]]
// CHECK-NEXT: %[[FLAT_BITS:.*]] = simulation.packed.flatten %[[RANGE_BASE]]
// CHECK: %[[SHIFTED_BITS:.*]] = arith.shrui %[[FLAT_BITS]], {{.*}}
// CHECK-NEXT: {{.*}} = arith.trunci %[[SHIFTED_BITS]] : i8 to i4
// CHECK: %[[WRITE_BASE:.*]] = simulation.managed.load %[[BITS_REF]]
// CHECK-NEXT: %[[WRITE_FLAT:.*]] = simulation.packed.flatten %[[WRITE_BASE]]
// CHECK: %[[WRITE_UPDATED:.*]] = simulation.bits.dyn_insert {{.*}} into %[[WRITE_FLAT]] at {{.*}} : (i8, i4, i66) -> i8
// CHECK-NEXT: %[[WRITE_REBUILT:.*]] = simulation.packed.unflatten %[[WRITE_UPDATED]]
// CHECK-NEXT: simulation.managed.store %[[WRITE_REBUILT]] to %[[BITS_REF]]
// CHECK: simulation.ref.store
// CHECK: simulation.call @{{unit_[0-9]+}}({{.*}}) {simulation.vpi_call_site = @{{[^}]+}}} : (!simulation.context, i32) -> ()
// The common interface receiver lets canonicalization share one dominating
// dynamic-class guard across all three stream operations.
// CHECK: simulation.class.is_instance {{.*}} is @{{.*}}supported_object
// CHECK: simulation.class.cast {{.*}} to !simulation.class_handle<@{{.*}}supported_object>
// CHECK: arith.constant {{.*}} -8545228632546703407 : i64
// CHECK: simulation.managed.store
// CHECK: arith.constant {{.*}} 1442695040888963407 : i64
// CHECK: simulation.managed.store
// CHECK: simulation.string.format_integer
// CHECK: simulation.string.literal ":"
// CHECK: simulation.string.concat
// CHECK: simulation.string.format_integer
// CHECK: simulation.string.concat
// CHECK-COUNT-2: simulation.string.scan_field
// CHECK-COUNT-2: simulation.string.parse_integer
// CHECK-COUNT-2: simulation.managed.store
// CHECK: {{.*}} = simulation.event.create
// CHECK: simulation.class.field_ref {{.*}} : {{.*}} -> !simulation.managed_ref<!simulation.event
// CHECK: simulation.managed.store {{.*}} : !simulation.event
// CHECK-NOT: talos.sv.
