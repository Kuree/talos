// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.root @s0.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 0 : i64
  }> {
    talos.sv.symbol.compilation_unit @s1 <{
      hierarchical_name = "$unit", node_id = 1 : i64
    }> {
      talos.sv.type.class_type @s2.callee <{
        bitstream_width = 32 : i64, constructor_path = "callee::new",
        constructor_symbol = @s0.$root::@s1::@s2.callee::@s18.new,
        declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "callee", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "callee", node_id = 2 : i64,
        semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>,
        this_variable_path = "callee::this",
        this_variable_symbol = @s0.$root::@s1::@s2.callee::@s11.this
      }> {
        talos.sv.symbol.class_property @s3.value <{
          hierarchical_name = "callee::value", name = "value",
          node_id = 3 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.subroutine @s4.default_value <{
          hierarchical_name = "callee::default_value", name = "default_value",
          node_id = 4 : i64,
          return_variable_path = "callee::default_value.default_value",
          return_variable_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value::@s5.default_value,
          semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "callee::default_value.this",
          this_variable_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value::@s6.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.return <{node_id = 5 : i64}> {
            talos.sv.expression.named_value <{
              node_id = 6 : i64,
              referenced_path = "callee::value",
              referenced_symbol = @s0.$root::@s1::@s2.callee::@s3.value,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> attributes {
              is_signed = true
            } {}
          }
          talos.sv.symbol.variable @s5.default_value <{
            hierarchical_name = "callee::default_value.default_value",
            is_compiler_generated, name = "default_value", node_id = 7 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {}
          talos.sv.symbol.variable @s6.this <{
            hierarchical_name = "callee::default_value.this",
            is_compiler_generated, is_const, name = "this", node_id = 8 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
          }> {}
        }
        talos.sv.symbol.subroutine @s7.read <{
          hierarchical_name = "callee::read", name = "read", node_id = 9 : i64,
          return_variable_path = "callee::read.read",
          return_variable_symbol = @s0.$root::@s1::@s2.callee::@s7.read::@s9.read,
          semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "callee::read.this",
          this_variable_symbol = @s0.$root::@s1::@s2.callee::@s7.read::@s10.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.return <{node_id = 10 : i64}> {
            talos.sv.expression.named_value <{
              node_id = 11 : i64,
              referenced_path = "callee::read.argument",
              referenced_symbol = @s0.$root::@s1::@s2.callee::@s7.read::@s8.argument,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> attributes {
              is_signed = true
            } {}
          }
          talos.sv.symbol.formal_argument @s8.argument <{
            direction = 0 : i32, hierarchical_name = "callee::read.argument",
            name = "argument", node_id = 12 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "default_value",
              constraint_restrictions = [], defaulted_arguments = array<i64>,
              has_inline_constraints = false, has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false,
              node_id = 13 : i64,
              referenced_path = "callee::default_value",
              referenced_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
              subroutine_kind = 0 : i32
            }> attributes {
              is_signed = true
            } {}
          }
          talos.sv.symbol.variable @s9.read <{
            hierarchical_name = "callee::read.read", is_compiler_generated,
            name = "read", node_id = 14 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {}
          talos.sv.symbol.variable @s10.this <{
            hierarchical_name = "callee::read.this", is_compiler_generated,
            is_const, name = "this", node_id = 15 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
          }> {}
        }
        talos.sv.symbol.subroutine @s18.new <{
          hierarchical_name = "callee::new", is_constructor, name = "new",
          node_id = 27 : i64,
          semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "callee::new.this",
          this_variable_symbol = @s0.$root::@s1::@s2.callee::@s18.new::@s20.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.symbol.formal_argument @s19.argument <{
            direction = 0 : i32, hierarchical_name = "callee::new.argument",
            name = "argument", node_id = 28 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "default_value",
              constraint_restrictions = [], defaulted_arguments = array<i64>,
              has_inline_constraints = false, has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false,
              node_id = 29 : i64,
              referenced_path = "callee::default_value",
              referenced_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
              subroutine_kind = 0 : i32
            }> attributes {
              is_signed = true
            } {}
          }
          talos.sv.symbol.variable @s20.this <{
            hierarchical_name = "callee::new.this", is_compiler_generated,
            is_const, name = "this", node_id = 30 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
          }> {}
        }
        talos.sv.symbol.variable @s11.this <{
          hierarchical_name = "callee::this", is_compiler_generated,
          is_const, name = "this", node_id = 16 : i64,
          semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
        }> {}
      }
      talos.sv.type.class_type @s12.caller <{
        bitstream_width = 64 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "caller", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "caller", node_id = 17 : i64,
        semantic_type = !talos.class_handle<@s0.$root::@s1::@s12.caller>,
        this_variable_path = "caller::this",
        this_variable_symbol = @s0.$root::@s1::@s12.caller::@s17.this
      }> {
        talos.sv.symbol.class_property @s13.target <{
          hierarchical_name = "caller::target", name = "target",
          node_id = 18 : i64,
          semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
        }> {}
        talos.sv.symbol.subroutine @s14.invoke <{
          hierarchical_name = "caller::invoke", name = "invoke",
          node_id = 19 : i64, return_variable_path = "caller::invoke.invoke",
          return_variable_symbol = @s0.$root::@s1::@s12.caller::@s14.invoke::@s15.invoke,
          semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "caller::invoke.this",
          this_variable_symbol = @s0.$root::@s1::@s12.caller::@s14.invoke::@s16.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.return <{node_id = 20 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "read",
              constraint_restrictions = [],
              defaulted_arguments = array<i64: 1>,
              has_inline_constraints = false, has_iterator_expression = false,
              has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false,
              node_id = 21 : i64, referenced_path = "callee::read",
              referenced_symbol = @s0.$root::@s1::@s2.callee::@s7.read,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
              subroutine_kind = 0 : i32
            }> attributes {
              is_signed = true
            } {
              talos.sv.expression.named_value <{
                node_id = 22 : i64,
                referenced_path = "caller::target",
                referenced_symbol = @s0.$root::@s1::@s12.caller::@s13.target,
                semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
              }> attributes {
                is_signed = false
              } {}
              talos.sv.expression.call <{
                argument_count = 0 : i64, callee_name = "default_value",
                constraint_restrictions = [], defaulted_arguments = array<i64>,
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false, has_this_class = false, is_super_class = false,
                is_system_call = false, node_id = 23 : i64,
                referenced_path = "callee::default_value",
                referenced_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
                subroutine_kind = 0 : i32
              }> attributes {
                is_signed = true
              } {}
            }
          }
          talos.sv.symbol.variable @s15.invoke <{
            hierarchical_name = "caller::invoke.invoke", is_compiler_generated,
            name = "invoke", node_id = 24 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {}
          talos.sv.symbol.variable @s16.this <{
            hierarchical_name = "caller::invoke.this", is_compiler_generated,
            is_const, name = "this", node_id = 25 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s12.caller>
          }> {}
        }
        talos.sv.symbol.subroutine @s21.make <{
          hierarchical_name = "caller::make", name = "make", node_id = 31 : i64,
          return_variable_path = "caller::make.make",
          return_variable_symbol = @s0.$root::@s1::@s12.caller::@s21.make::@s22.make,
          semantic_type = !talos.subroutine<() -> !talos.class_handle<@s0.$root::@s1::@s2.callee>, false>,
          subroutine_kind = 0 : i32,
          this_variable_path = "caller::make.this",
          this_variable_symbol = @s0.$root::@s1::@s12.caller::@s21.make::@s23.this
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.return <{node_id = 32 : i64}> {
            talos.sv.expression.new_class <{
              is_super_class = false, node_id = 33 : i64,
              semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.call <{
                argument_count = 1 : i64, callee_name = "new",
                constraint_restrictions = [],
                defaulted_arguments = array<i64: 1>,
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false, has_this_class = false, is_super_class = false,
                is_system_call = false, node_id = 34 : i64,
                referenced_path = "callee::new",
                referenced_symbol = @s0.$root::@s1::@s2.callee::@s18.new,
                semantic_type = !talos.void, subroutine_kind = 0 : i32
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.call <{
                  argument_count = 0 : i64, callee_name = "default_value",
                  constraint_restrictions = [],
                  defaulted_arguments = array<i64>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = false, is_super_class = false,
                  is_system_call = false, node_id = 35 : i64,
                  referenced_path = "callee::default_value",
                  referenced_symbol = @s0.$root::@s1::@s2.callee::@s4.default_value,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
                  subroutine_kind = 0 : i32
                }> attributes {
                  is_signed = true
                } {}
              }
            }
          }
          talos.sv.symbol.variable @s22.make <{
            hierarchical_name = "caller::make.make", is_compiler_generated,
            name = "make", node_id = 36 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s2.callee>
          }> {}
          talos.sv.symbol.variable @s23.this <{
            hierarchical_name = "caller::make.this", is_compiler_generated,
            is_const, name = "this", node_id = 37 : i64,
            semantic_type = !talos.class_handle<@s0.$root::@s1::@s12.caller>
          }> {}
        }
        talos.sv.symbol.variable @s17.this <{
          hierarchical_name = "caller::this", is_compiler_generated,
          is_const, name = "this", node_id = 26 : i64,
          semantic_type = !talos.class_handle<@s0.$root::@s1::@s12.caller>
        }> {}
      }
    }
  }
}

// CHECK: simulation.func private @[[DEFAULT:unit_[0-9]+]]({{.*}}!simulation.class_handle<@[[CALLEE:__talos_class_[^>]+]]>
// CHECK-SAME: simulation.hierarchical_name = "callee::default_value"
// CHECK: simulation.func private @[[READ:unit_[0-9]+]]({{.*}}!simulation.class_handle<@[[CALLEE]]>{{.*}}i32
// CHECK-SAME: simulation.hierarchical_name = "callee::read"
// CHECK: simulation.func private @[[NEW:unit_[0-9]+]]({{.*}}!simulation.class_handle<@[[CALLEE]]>{{.*}}i32
// CHECK-SAME: simulation.hierarchical_name = "callee::new"
// CHECK: simulation.func private @{{unit_[0-9]+}}({{.*}}%[[CALLER_THIS:arg[0-9]+]]: !simulation.class_handle<@[[CALLER:__talos_class_[^>]+]]>
// CHECK-SAME: simulation.hierarchical_name = "caller::invoke"
// CHECK: %[[TARGET_REF:.*]] = simulation.class.field_ref %[[CALLER_THIS]]{{.*}} -> !simulation.managed_ref<!simulation.class_handle<@[[CALLEE]]>, @[[CALLER]]>
// CHECK: %[[TARGET:.*]] = simulation.managed.load %[[TARGET_REF]]{{.*}} -> !simulation.class_handle<@[[CALLEE]]>
// CHECK-NOT: simulation.class.cast
// CHECK: %[[DEFAULT_VALUE:.*]] = simulation.class.direct_call @[[DEFAULT]] %[[TARGET]]()
// CHECK-NEXT: simulation.termination.requested
// CHECK: %[[RESULT:.*]] = simulation.class.direct_call @[[READ]] %[[TARGET]](%[[DEFAULT_VALUE]])
// CHECK-NEXT: simulation.termination.requested
// CHECK: simulation.return %[[RESULT]] : i32
// CHECK: simulation.func private @{{unit_[0-9]+}}(%[[CONTEXT:arg[0-9]+]]: !simulation.context{{.*}}) -> !simulation.class_handle<@[[CALLEE]]>
// CHECK-SAME: simulation.hierarchical_name = "caller::make"
// CHECK: %[[OBJECT:.*]] = simulation.class.alloc %[[CONTEXT]] : !simulation.context -> !simulation.class_handle<@[[CALLEE]]>
// CHECK: %[[CONSTRUCTOR_DEFAULT:.*]] = simulation.class.direct_call @[[DEFAULT]] %[[OBJECT]]()
// CHECK-NEXT: simulation.termination.requested
// CHECK: simulation.class.direct_call @[[NEW]] %[[OBJECT]](%[[CONSTRUCTOR_DEFAULT]])
// CHECK: simulation.return %[[OBJECT]] : !simulation.class_handle<@[[CALLEE]]>
