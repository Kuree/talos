// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.child <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "child", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "child", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.child>, this_variable_path = "child::this", this_variable_symbol = @s1.$root::@s2::@s3.child::@s39.this}> {
        talos.sv.symbol.class_property @s4.data <{hierarchical_name = "child::data", name = "data", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.dynarray<!talos.integral<8, false, false, 7 : 0, byte>>}> {
        }
        talos.sv.symbol.class_property @s5.items <{hierarchical_name = "child::items", name = "items", node_id = 5 : i64, rand_mode = 1 : i32, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> {
        }
        talos.sv.symbol.constraint_block @s6.sized <{hierarchical_name = "child::sized", name = "sized", node_id = 6 : i64, this_variable_path = "child::sized.this", this_variable_symbol = @s1.$root::@s2::@s3.child::@s6.sized::@s7.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 7 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> {
              talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.$unit", system_scope_path = "child::sized", system_scope_symbol = @s1.$root::@s2::@s3.child::@s6.sized}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "child::data", referenced_symbol = @s1.$root::@s2::@s3.child::@s4.data, semantic_type = !talos.dynarray<!talos.integral<8, false, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s7.this <{hierarchical_name = "child::sized.this", is_compiler_generated, is_const, name = "this", node_id = 13 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.child>}> {
          }
        }
        talos.sv.symbol.subroutine @s8.randomize <{hierarchical_name = "child::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 14 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 15 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.pre_randomize <{hierarchical_name = "child::pre_randomize", is_builtin, name = "pre_randomize", node_id = 16 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.post_randomize <{hierarchical_name = "child::post_randomize", is_builtin, name = "post_randomize", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.get_randstate <{hierarchical_name = "child::get_randstate", is_builtin, name = "get_randstate", node_id = 20 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 21 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.set_randstate <{hierarchical_name = "child::set_randstate", is_builtin, name = "set_randstate", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 23 : i64}> {
          }
          talos.sv.symbol.formal_argument @s13.state <{direction = 0 : i32, hierarchical_name = "child::set_randstate.state", name = "state", node_id = 24 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s14.srandom <{hierarchical_name = "child::srandom", is_builtin, name = "srandom", node_id = 25 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 26 : i64}> {
          }
          talos.sv.symbol.formal_argument @s15.seed <{direction = 0 : i32, hierarchical_name = "child::srandom.seed", name = "seed", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s16.rand_mode <{hierarchical_name = "child::rand_mode", is_builtin, name = "rand_mode", node_id = 28 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 29 : i64}> {
          }
          talos.sv.symbol.formal_argument @s17.on_ff <{direction = 0 : i32, hierarchical_name = "child::rand_mode.on_ff", name = "on_ff", node_id = 30 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s18.constraint_mode <{hierarchical_name = "child::constraint_mode", is_builtin, name = "constraint_mode", node_id = 31 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 32 : i64}> {
          }
          talos.sv.symbol.formal_argument @s19.on_ff <{direction = 0 : i32, hierarchical_name = "child::constraint_mode.on_ff", name = "on_ff", node_id = 33 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s39.this <{hierarchical_name = "child::this", is_compiler_generated, is_const, name = "this", node_id = 64 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.child>}> {
        }
      }
      talos.sv.type.class_type @s20.parent <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "parent", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "parent", node_id = 34 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.parent>, this_variable_path = "parent::this", this_variable_symbol = @s1.$root::@s2::@s20.parent::@s38.this}> {
        talos.sv.symbol.class_property @s21.c <{hierarchical_name = "parent::c", name = "c", node_id = 35 : i64, rand_mode = 1 : i32, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.child>}> {
        }
        talos.sv.symbol.subroutine @s22.randomize <{hierarchical_name = "parent::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 36 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 37 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s23.pre_randomize <{hierarchical_name = "parent::pre_randomize", is_builtin, name = "pre_randomize", node_id = 38 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 39 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s24.post_randomize <{hierarchical_name = "parent::post_randomize", is_builtin, name = "post_randomize", node_id = 40 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 41 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s25.get_randstate <{hierarchical_name = "parent::get_randstate", is_builtin, name = "get_randstate", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 43 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s26.set_randstate <{hierarchical_name = "parent::set_randstate", is_builtin, name = "set_randstate", node_id = 44 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 45 : i64}> {
          }
          talos.sv.symbol.formal_argument @s27.state <{direction = 0 : i32, hierarchical_name = "parent::set_randstate.state", name = "state", node_id = 46 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s28.srandom <{hierarchical_name = "parent::srandom", is_builtin, name = "srandom", node_id = 47 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 48 : i64}> {
          }
          talos.sv.symbol.formal_argument @s29.seed <{direction = 0 : i32, hierarchical_name = "parent::srandom.seed", name = "seed", node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s30.rand_mode <{hierarchical_name = "parent::rand_mode", is_builtin, name = "rand_mode", node_id = 50 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 51 : i64}> {
          }
          talos.sv.symbol.formal_argument @s31.on_ff <{direction = 0 : i32, hierarchical_name = "parent::rand_mode.on_ff", name = "on_ff", node_id = 52 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s32.constraint_mode <{hierarchical_name = "parent::constraint_mode", is_builtin, name = "constraint_mode", node_id = 53 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 54 : i64}> {
          }
          talos.sv.symbol.formal_argument @s33.on_ff <{direction = 0 : i32, hierarchical_name = "parent::constraint_mode.on_ff", name = "on_ff", node_id = 55 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s38.this <{hierarchical_name = "parent::this", is_compiler_generated, is_const, name = "this", node_id = 63 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.parent>}> {
        }
      }
    }
    talos.sv.symbol.instance @s34.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 56 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s35.top <{hierarchical_name = "top", name = "top", node_id = 57 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s36.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 58 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.parent>}> {
        }
        talos.sv.symbol.procedural_block @s37 <{hierarchical_name = "top", node_id = 59 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s34.top::@s35.top}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s34.top::@s35.top::@s36.p, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.parent>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// A nested rand container participates in the child's constraint solve. Its
// size is resized before element randomization. Both the constrained dynamic
// array and the unconstrained queue are gated by the outer rand handle, a
// non-null child, and their respective child rand_mode bits.
// CHECK-LABEL: simulation.func private @{{unit_[0-9]+}}{{.*}}simulation.hierarchical_name = "top"
// CHECK: %[[CHILD_REF:.*]] = simulation.class.field_ref {{.*}}[@__talos_class_s20_parent_field_0]
// CHECK: %[[MODE_CHILD:.*]] = simulation.managed.load %[[CHILD_REF]]
// CHECK: simulation.class.field_ref %[[MODE_CHILD]][@__talos_class_s3_child_field___talos_constraint_mode]
// CHECK: ^{{bb[0-9]+}}({{.*}}):
// CHECK: %[[SIZE_CHILD:.*]] = simulation.managed.load %[[CHILD_REF]]
// CHECK: %[[SIZE_NULL:.*]] = simulation.managed.is_null %[[SIZE_CHILD]]
// CHECK: cf.cond_br %[[SIZE_NULL]], ^[[SIZE_MERGE:bb[0-9]+]]({{.*}}%false{{.*}}), ^[[SIZE_OBJECT:bb[0-9]+]]
// CHECK: ^[[SIZE_OBJECT]]:
// CHECK: %[[SIZE_REF:.*]] = simulation.class.field_ref %[[SIZE_CHILD]][@__talos_class_s3_child_field_0]
// CHECK: %[[OLD_ARRAY:.*]] = simulation.managed.load %[[SIZE_REF]]
// CHECK: simulation.class.field_ref %[[SIZE_CHILD]][@__talos_class_s3_child_field___talos_rand_mode]
// CHECK: simulation.container.size %[[OLD_ARRAY]]
// CHECK: ^[[SIZE_MERGE]]({{.*}}, %[[CHILD_SIZE_ENABLED:.*]]: i1, {{.*}}: i64):
// CHECK: arith.andi {{.*}}, %[[CHILD_SIZE_ENABLED]] : i1
// CHECK: %[[COMMIT_CHILD:.*]] = simulation.managed.load %[[CHILD_REF]]
// CHECK: %[[COMMIT_ARRAY_REF:.*]] = simulation.class.field_ref %[[COMMIT_CHILD]][@__talos_class_s3_child_field_0]
// CHECK: simulation.managed.load %[[COMMIT_ARRAY_REF]]
// CHECK: ^{{bb[0-9]+}}(%[[COMMIT_OLD:[0-9]+]]: !simulation.dynamic_array<
// CHECK: %[[RESIZED:.*]] = simulation.container.create_like %[[COMMIT_OLD]], %[[COMMIT_OLD]],
// CHECK: simulation.managed.store %[[RESIZED]] to %[[COMMIT_ARRAY_REF]]
// CHECK: %[[ARRAY_CHILD:.*]] = simulation.managed.load %[[CHILD_REF]]
// CHECK: %[[ARRAY_NULL:.*]] = simulation.managed.is_null %[[ARRAY_CHILD]]
// CHECK: cf.cond_br %[[ARRAY_NULL]], ^[[AFTER_ARRAY:bb[0-9]+]], ^[[ARRAY_MODE:bb[0-9]+]]
// CHECK: simulation.container.write [[ARRAY:%[^,]+]],
// CHECK: ^[[ARRAY_MODE]]:
// CHECK: %[[ARRAY_MODE_REF:.*]] = simulation.class.field_ref %[[ARRAY_CHILD]][@__talos_class_s3_child_field___talos_rand_mode]
// CHECK: %[[ARRAY_MODES:.*]] = simulation.managed.load %[[ARRAY_MODE_REF]]
// CHECK: arith.andi %[[ARRAY_MODES]], {{.*}}1
// CHECK: cf.cond_br {{.*}}, ^[[ARRAY_ACTIVE:bb[0-9]+]], ^[[AFTER_ARRAY]]
// CHECK: ^[[ARRAY_ACTIVE]]:
// CHECK: %[[ARRAY_REF:.*]] = simulation.class.field_ref %[[ARRAY_CHILD]][@__talos_class_s3_child_field_0]
// CHECK: [[ARRAY]] = simulation.managed.load %[[ARRAY_REF]]
// CHECK: %[[ARRAY_SIZE:.*]] = simulation.container.size [[ARRAY]]
// CHECK: %[[QUEUE_CHILD:.*]] = simulation.managed.load %[[CHILD_REF]]
// CHECK: %[[QUEUE_NULL:.*]] = simulation.managed.is_null %[[QUEUE_CHILD]]
// CHECK: cf.cond_br %[[QUEUE_NULL]], {{.*}}, ^[[QUEUE_MODE:bb[0-9]+]]
// CHECK: simulation.container.write [[QUEUE:%[^,]+]],
// CHECK: ^[[QUEUE_MODE]]:
// CHECK: %[[QUEUE_MODE_REF:.*]] = simulation.class.field_ref %[[QUEUE_CHILD]][@__talos_class_s3_child_field___talos_rand_mode]
// CHECK: %[[QUEUE_MODES:.*]] = simulation.managed.load %[[QUEUE_MODE_REF]]
// CHECK: arith.andi %[[QUEUE_MODES]], {{.*}}2
// CHECK: %[[QUEUE_REF:.*]] = simulation.class.field_ref %[[QUEUE_CHILD]][@__talos_class_s3_child_field_1]
// CHECK: [[QUEUE]] = simulation.managed.load %[[QUEUE_REF]]
// CHECK: simulation.container.size [[QUEUE]]
// CHECK-NOT: simulation.container.create_like [[QUEUE]]
