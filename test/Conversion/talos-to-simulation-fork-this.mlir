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
        bitstream_width = 32 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "C", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>,
        this_variable_path = "C::this",
        this_variable_symbol = @s1.$root::@s2::@s3.C::@s7.this
      }> {
        talos.sv.symbol.class_property @s4.value <{
          hierarchical_name = "C::value", name = "value", node_id = 4 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.subroutine @s5.spawn <{
          hierarchical_name = "C::spawn", name = "spawn", node_id = 5 : i64,
          semantic_type = !talos.subroutine<() -> !talos.void, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "C::spawn.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.spawn::@s6.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{
            block_kind = 3 : i32, node_id = 6 : i64
          }> {
            talos.sv.statement.block <{node_id = 7 : i64}> {
              talos.sv.statement.timed <{node_id = 8 : i64}> {
                talos.sv.timing.delay <{node_id = 9 : i64}> {
                  talos.sv.expression.integer_literal <{
                    constant_value = "1", is_declared_unsized = true, node_id = 10 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                }
                talos.sv.statement.expression_statement <{
                  node_id = 11 : i64
                }> {
                  talos.sv.expression.assignment <{
                    assignment_kind = 0 : i32,
                    node_id = 12 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 13 : i64,
                      referenced_path = "C::value",
                      referenced_symbol = @s1.$root::@s2::@s3.C::@s4.value,
                      semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                    }> attributes {
                      is_signed = true
                    } {}
                    talos.sv.expression.integer_literal <{
                      constant_value = "7", is_declared_unsized = true, node_id = 14 : i64,
                      semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                    }> attributes {
                      is_signed = true
                    } {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @s6.this <{
            hierarchical_name = "C::spawn.this", is_compiler_generated,
            is_const, name = "this", node_id = 15 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.subroutine @s10.wait_value <{
          hierarchical_name = "C::wait_value", name = "wait_value",
          node_id = 100 : i64,
          semantic_type = !talos.subroutine<() -> (), true>,
          subroutine_kind = 1 : i32,
          this_variable_path = "C::wait_value.this",
          this_variable_symbol = @s1.$root::@s2::@s3.C::@s10.wait_value::@s11.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{
            block_kind = 3 : i32, node_id = 101 : i64
          }> {
            talos.sv.statement.block <{node_id = 102 : i64}> {
              talos.sv.statement.wait <{node_id = 103 : i64}> {
                talos.sv.expression.binary_op <{
                  node_id = 104 : i64,
                  operator_kind = 9 : i32,
                  semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 105 : i64,
                    referenced_path = "C::value",
                    referenced_symbol = @s1.$root::@s2::@s3.C::@s4.value,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                  talos.sv.expression.integer_literal <{
                    constant_value = "7", is_declared_unsized = true, node_id = 106 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                }
                talos.sv.statement.empty <{node_id = 107 : i64}> {}
              }
            }
          }
          talos.sv.symbol.variable @s11.this <{
            hierarchical_name = "C::wait_value.this", is_compiler_generated,
            is_const, name = "this", node_id = 108 : i64,
            semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
          }> {}
        }
        talos.sv.symbol.variable @s7.this <{
          hierarchical_name = "C::this", is_compiler_generated, is_const,
          name = "this", node_id = 16 : i64,
          semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>
        }> {}
      }
    }
    talos.sv.symbol.instance @s8.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 17 : i64, referenced_path = "top", referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s9.top <{
        hierarchical_name = "top", name = "top", node_id = 18 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {}
    }
  }
}

// CHECK: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} fork hierarchy "C::spawn.$fork.6.0"
// CHECK-LABEL: simulation.func private @{{.*}}.fork.6.0.0(
// CHECK-SAME: %[[THIS:arg[0-9]+]]: !simulation.class_handle<@__talos_class_s3_C>
// CHECK: simulation.suspend.delay
// CHECK: simulation.class.field_ref %[[THIS]][@{{.*}}]
// CHECK: simulation.hierarchical_name = "C::wait_value.$fork.101.0"
// CHECK: %[[CELL:.*]] = simulation.class.field_ref %arg1
// CHECK: %[[WATCH:.*]] = simulation.managed.watch field %[[CELL]]
// CHECK: simulation.suspend.change %[[WATCH]]
// CHECK-SAME: schedule.condition_wait
// CHECK-NOT: talos.sv.
