// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.nested_container_methods <{
    definition_kind = 0 : i32,
    hierarchical_name = "nested_container_methods",
    name = "nested_container_methods",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.nested_container_methods <{
      hierarchical_name = "nested_container_methods",
      is_uninstantiated = false,
      name = "nested_container_methods",
      node_id = 3 : i64,
      referenced_path = "nested_container_methods",
      referenced_symbol = @s0.nested_container_methods
    }> {
      talos.sv.symbol.instance_body @s4.nested_container_methods <{
        hierarchical_name = "nested_container_methods",
        name = "nested_container_methods",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.all <{
          hierarchical_name = "nested_container_methods.all",
          lifetime = 1 : i32,
          name = "all",
          node_id = 5 : i64,
          semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, false>
        }> {
        }
        talos.sv.symbol.statement_block @s20 <{
          block_kind = 0 : i32,
          hierarchical_name = "nested_container_methods",
          node_id = 20 : i64
        }> {
          talos.sv.symbol.iterator @s21.assoc_index <{
            array_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, false>,
            hierarchical_name = "nested_container_methods.assoc_index",
            index_method_name = "",
            is_const,
            name = "assoc_index",
            node_id = 21 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
          }
          talos.sv.symbol.iterator @s22.queue_index <{
            array_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>,
            hierarchical_name = "nested_container_methods.queue_index",
            index_method_name = "",
            is_const,
            name = "queue_index",
            node_id = 22 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
          }
        }

        // UVM's resource pool uses all[precedence].push_front(resource).
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "nested_container_methods",
          node_id = 6 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 7 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 2 : i64,
              callee_name = "push_front",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 8 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 0 : i32
            }> {
              talos.sv.expression.element_select <{
                node_id = 9 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 10 : i64,
                  referenced_path = "nested_container_methods.all",
                  referenced_symbol = @s1.$root::@s3.nested_container_methods::@s4.nested_container_methods::@s5.all,
                  semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, false>
                }> {
                }
                talos.sv.expression.integer_literal <{
                  constant_value = "7",
                  node_id = 11 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {
                }
              }
              talos.sv.expression.integer_literal <{
                constant_value = "42",
                node_id = 12 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {
              }
            }
          }
        }

        // The companion UVM path uses all[precedence].push_back(resource).
        talos.sv.symbol.procedural_block @s13 <{
          hierarchical_name = "nested_container_methods",
          node_id = 13 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 14 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 2 : i64,
              callee_name = "push_back",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 15 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 0 : i32
            }> {
              talos.sv.expression.element_select <{
                node_id = 16 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 17 : i64,
                  referenced_path = "nested_container_methods.all",
                  referenced_symbol = @s1.$root::@s3.nested_container_methods::@s4.nested_container_methods::@s5.all,
                  semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, false>
                }> {
                }
                talos.sv.expression.integer_literal <{
                  constant_value = "7",
                  node_id = 18 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {
                }
              }
              talos.sv.expression.integer_literal <{
                constant_value = "43",
                node_id = 19 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> attributes {
                is_signed = true
              } {
              }
            }
          }
        }

        // When the inner queue traversal finishes, its exit edge must carry
        // the current associative key to the outer traversal step.
        talos.sv.symbol.procedural_block @s23 <{
          hierarchical_name = "nested_container_methods",
          node_id = 23 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.foreach_loop <{
            loop_dimensions = [
              {
                has_iterator = true,
                has_static_range = false,
                iterator_path = "nested_container_methods.assoc_index",
                iterator_symbol = @s1.$root::@s4.nested_container_methods::@s20::@s21.assoc_index,
                iterator_type = !talos.integral<32, true, false, 31 : 0, int>
              },
              {
                has_iterator = true,
                has_static_range = false,
                iterator_path = "nested_container_methods.queue_index",
                iterator_symbol = @s1.$root::@s4.nested_container_methods::@s20::@s22.queue_index,
                iterator_type = !talos.integral<32, true, false, 31 : 0, int>
              }
            ],
            node_id = 24 : i64
          }> {
            talos.sv.expression.named_value <{
              node_id = 25 : i64,
              referenced_path = "nested_container_methods.all",
              referenced_symbol = @s1.$root::@s3.nested_container_methods::@s4.nested_container_methods::@s5.all,
              semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, false>
            }> {
            }
            talos.sv.statement.empty <{node_id = 26 : i64}> {
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ORIGINAL_PARENT:.*]] = simulation.ref.load %[[PARENT_REF:arg[0-9]+]]
// CHECK: %[[ORIGINAL_QUEUE:.*]] = simulation.assoc.read %[[ORIGINAL_PARENT]],
// Only an associative-array default value needs a clone; an existing entry
// mutates in place so outstanding element references retain identity.
// CHECK: simulation.assoc.has_default
// CHECK: simulation.container.clone %{{.*}}
// CHECK: ^{{bb[0-9]+}}(%[[READY_QUEUE:.*]]: !simulation.queue<i32, 0>):
// CHECK: ^{{bb[0-9]+}}(%[[MUTATED_QUEUE:.*]]: !simulation.queue<i32, 0>):
// CHECK: simulation.queue.insert {{.*}} into %[[MUTATED_QUEUE]]
// CHECK: cf.cond_br %{{.+}}, ^[[PUBLISH:bb[0-9]+]], ^bb
// CHECK: ^[[PUBLISH]]:
// The parent is reloaded after mutation so argument/with-clause side effects
// to sibling elements are retained by the recursive writeback.
// CHECK: %[[FRESH_PARENT:.*]] = simulation.ref.load %[[PARENT_REF]]
// CHECK: simulation.assoc.write %[[FRESH_PARENT]], {{.*}}, %[[MUTATED_QUEUE]] <{owned}>

// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[BACK_ORIGINAL_PARENT:.*]] = simulation.ref.load %[[BACK_PARENT_REF:arg[0-9]+]]
// CHECK: %[[BACK_ORIGINAL_QUEUE:.*]] = simulation.assoc.read %[[BACK_ORIGINAL_PARENT]],
// CHECK: simulation.assoc.has_default
// CHECK: simulation.container.clone %{{.*}}
// CHECK: ^{{bb[0-9]+}}(%[[BACK_READY_QUEUE:.*]]: !simulation.queue<i32, 0>):
// CHECK: ^{{bb[0-9]+}}(%[[BACK_MUTATED_QUEUE:.*]]: !simulation.queue<i32, 0>):
// CHECK-NOT: simulation.container.size %[[BACK_MUTATED_QUEUE]]
// CHECK: simulation.queue.push_back {{.*}} into %[[BACK_MUTATED_QUEUE]]
// CHECK: cf.cond_br %{{.+}}, ^[[BACK_PUBLISH:bb[0-9]+]], ^bb
// CHECK: ^[[BACK_PUBLISH]]:
// CHECK: %[[BACK_FRESH_PARENT:.*]] = simulation.ref.load %[[BACK_PARENT_REF]]
// CHECK: simulation.assoc.write %[[BACK_FRESH_PARENT]], {{.*}}, %[[BACK_MUTATED_QUEUE]] <{owned}>

// CHECK-LABEL: simulation.func private @unit_2
// CHECK: simulation.assoc.traverse
// CHECK: ^[[HEADER:bb[0-9]+]](%[[KEY:.*]]: i32, %[[VALID:.*]]: i1):
// CHECK: cf.cond_br %[[VALID]]
// CHECK: simulation.container.size
// CHECK: cf.cond_br %{{.*}}, ^[[HEADER]](%[[KEY]], %{{.*}} : i32, i1), ^[[STEP:bb[0-9]+]]
// CHECK: ^[[STEP]]:
// CHECK: simulation.assoc.traverse {{.*}}, %[[KEY]]
// CHECK-NOT: talos.sv.
