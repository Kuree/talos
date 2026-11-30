// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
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
    }> {
      talos.sv.type.class_type @s3.C <{
        bitstream_width = 0 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "C", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>,
        this_variable_path = "C::this",
        this_variable_symbol = @s1.$root::@s2::@s3.C::@s10.this
      }> {
        talos.sv.symbol.class_property @s4.flag <{
          hierarchical_name = "C::flag", name = "flag", node_id = 4 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.class_property @s14.flag2 <{
          hierarchical_name = "C::flag2", name = "flag2", node_id = 25 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.class_property @s5.q <{
          hierarchical_name = "C::q", name = "q", node_id = 5 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {}
        talos.sv.symbol.subroutine @s6.wait_flag <{
          hierarchical_name = "C::wait_flag", name = "wait_flag",
          node_id = 6 : i64,
          semantic_type = !talos.subroutine<(!talos.class_handle<@s1.$root::@s2::@s3.C>) -> (), true>,
          subroutine_kind = 1 : i32,
          this_variable_path = "C::wait_flag.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s6.wait_flag::@s7.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{
            block_kind = 3 : i32, node_id = 44 : i64
          }> {
            talos.sv.statement.block <{node_id = 45 : i64}> {
              talos.sv.statement.wait <{node_id = 7 : i64}> {
                talos.sv.expression.member_access <{
                  node_id = 8 : i64, referenced_path = "C::flag",
                  referenced_symbol = @s1.$root::@s2::@s3.C::@s4.flag,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  field_ordinal = 0 : i64, is_signed = true,
                  packed_offset = 0 : i64
                } {
                  talos.sv.expression.named_value <{
                    node_id = 9 : i64,
                    referenced_path = "C::wait_flag.phase",
                    referenced_symbol = @s1.$root::@s2::@s3.C::@s6.wait_flag::@s19.phase,
                    semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
                  }> attributes {
                    is_signed = false
                  } {}
                }
                talos.sv.statement.empty <{node_id = 11 : i64}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s19.phase <{
            direction = 0 : i32, hierarchical_name = "C::wait_flag.phase",
            name = "phase", node_id = 43 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
          talos.sv.symbol.variable @s7.this <{
            hierarchical_name = "C::wait_flag.this", is_compiler_generated,
            is_const, name = "this", node_id = 12 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.subroutine @s8.wait_q <{
          hierarchical_name = "C::wait_q", name = "wait_q", node_id = 13 : i64,
          semantic_type = !talos.subroutine<() -> (), true>,
          subroutine_kind = 1 : i32,
          this_variable_path = "C::wait_q.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s8.wait_q::@s9.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.wait <{node_id = 14 : i64}> {
            talos.sv.expression.binary_op <{
              node_id = 15 : i64, operator_kind = 14 : i32,
              semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.call <{
                argument_count = 1 : i64, callee_name = "size",
                constraint_restrictions = [], defaulted_arguments = array<i64: 0>,
                has_inline_constraints = false, has_iterator_expression = false,
                has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true,
                node_id = 16 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
                subroutine_kind = 0 : i32, system_library_cell = "work.$unit",
                system_scope_path = "C::wait_q",
                system_scope_symbol = @s1.$root::@s2::@s3.C::@s8.wait_q
              }> attributes {
                is_signed = true
              } {
                talos.sv.expression.named_value <{
                  node_id = 17 : i64,
                  referenced_path = "C::q",
                  referenced_symbol = @s1.$root::@s2::@s3.C::@s5.q,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> attributes {
                  is_signed = false
                } {}
              }
              talos.sv.expression.integer_literal <{
                constant_value = "0", is_declared_unsized = true, node_id = 18 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {}
            }
            talos.sv.statement.empty <{node_id = 19 : i64}> {}
          }
          talos.sv.symbol.variable @s9.this <{
            hierarchical_name = "C::wait_q.this", is_compiler_generated,
            is_const, name = "this", node_id = 20 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.subroutine @s15.wait_both <{
          hierarchical_name = "C::wait_both", name = "wait_both",
          node_id = 26 : i64, semantic_type = !talos.subroutine<() -> (), true>,
          subroutine_kind = 1 : i32,
          this_variable_path = "C::wait_both.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s15.wait_both::@s16.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.wait <{node_id = 27 : i64}> {
            talos.sv.expression.binary_op <{
              node_id = 28 : i64, operator_kind = 19 : i32,
              semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.binary_op <{
                node_id = 29 : i64, operator_kind = 9 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.named_value <{
                  node_id = 30 : i64,
                  referenced_path = "C::flag",
                  referenced_symbol = @s1.$root::@s2::@s3.C::@s4.flag,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {}
                talos.sv.expression.integer_literal <{
                  constant_value = "1", is_declared_unsized = true, node_id = 31 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {}
              }
              talos.sv.expression.binary_op <{
                node_id = 32 : i64, operator_kind = 9 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.named_value <{
                  node_id = 33 : i64,
                  referenced_path = "C::flag2",
                  referenced_symbol = @s1.$root::@s2::@s3.C::@s14.flag2,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {}
                talos.sv.expression.integer_literal <{
                  constant_value = "1", is_declared_unsized = true, node_id = 34 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {}
              }
            }
            talos.sv.statement.empty <{node_id = 35 : i64}> {}
          }
          talos.sv.symbol.variable @s16.this <{
            hierarchical_name = "C::wait_both.this", is_compiler_generated,
            is_const, name = "this", node_id = 36 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.subroutine @s17.wait_event <{
          hierarchical_name = "C::wait_event", name = "wait_event",
          node_id = 37 : i64, semantic_type = !talos.subroutine<() -> (), true>,
          subroutine_kind = 1 : i32,
          this_variable_path = "C::wait_event.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s17.wait_event::@s18.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.timed <{node_id = 38 : i64}> {
            talos.sv.timing.signal_event <{
              edge_kind = 0 : i32, has_iff = false, node_id = 39 : i64
            }> {
              talos.sv.expression.named_value <{
                node_id = 40 : i64,
                referenced_path = "C::flag",
                referenced_symbol = @s1.$root::@s2::@s3.C::@s4.flag,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {}
            }
            talos.sv.statement.empty <{node_id = 41 : i64}> {}
          }
          talos.sv.symbol.variable @s18.this <{
            hierarchical_name = "C::wait_event.this", is_compiler_generated,
            is_const, name = "this", node_id = 42 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.variable @s10.this <{
          hierarchical_name = "C::this", is_compiler_generated, is_const,
          name = "this", node_id = 21 : i64,
          semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
        }> {}
      }
    }
    talos.sv.symbol.instance @s11.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 22 : i64, referenced_path = "top",
      referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s12.top <{
        hierarchical_name = "top", name = "top", node_id = 23 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s13.c <{
          hierarchical_name = "top.c", lifetime = 1 : i32, name = "c",
          node_id = 24 : i64,
          semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
        }> {}
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @{{.*}}.fork.44.0.0(
// CHECK-SAME: simulation.hierarchical_name = "C::wait_flag.$fork.44.0"
// CHECK: %[[PHASE:.*]] = simulation.ref.load
// CHECK: %[[FIELD:.*]] = simulation.class.field_ref %[[PHASE]]
// CHECK: %[[FIELD_WATCH:.*]] = simulation.managed.watch field %[[FIELD]]
// CHECK: simulation.observer.bind
// CHECK-SAME: %[[FIELD_WATCH]]
// CHECK: simulation.suspend.observe
// CHECK: simulation.hierarchical_name = "C::wait_q"
// CHECK: %[[QUEUE_FIELD:.*]] = simulation.class.field_ref
// CHECK: %[[QUEUE_WATCH:.*]] = simulation.managed.watch field %[[QUEUE_FIELD]]
// The size watch is rebuilt at the wait from a null-guarded reload, so it is
// defined in the block that branches to the suspension.
// CHECK: simulation.observer.bind
// CHECK-SAME: %[[QUEUE_WATCH]], %[[SIZE_WATCH:[0-9]+]] :
// CHECK-SAME: captures 1 : !simulation.observer<i1>
// CHECK: %[[SIZE_WATCH]] = simulation.managed.watch container_size
// CHECK: simulation.hierarchical_name = "C::wait_both"
// CHECK: simulation.observer.bind
// CHECK-SAME: !simulation.managed_watch, !simulation.managed_watch
// CHECK: simulation.hierarchical_name = "C::wait_event"
// CHECK: %[[EVENT_FIELD:.*]] = simulation.class.field_ref
// CHECK: %[[EVENT_WATCH:.*]] = simulation.managed.watch field %[[EVENT_FIELD]]
// CHECK: %[[EVENT_OBSERVER:.*]] = simulation.observer.bind
// CHECK-SAME: values({{.*}}, %[[EVENT_WATCH]]
// CHECK: simulation.suspend.observe %[[EVENT_OBSERVER]],
// CHECK-NOT: simulation.suspend.change {{.*}}!simulation.managed_ref
// CHECK: simulation.func private @observer_
// CHECK-SAME: %{{.*}}: !simulation.class_handle
// CHECK: simulation.class.field_ref %{{.*}}
// CHECK-NOT: instance property reference has no this object
