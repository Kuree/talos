// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @top_body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @values <{hierarchical_name = "top.values", lifetime = 1 : i32, name = "values", node_id = 5 : i64, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> {}
        talos.sv.symbol.statement_block @loop_scope <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 6 : i64}> {
          talos.sv.symbol.iterator @j <{array_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>, hierarchical_name = "top.j", index_method_name = "", is_const, name = "j", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.foreach_loop <{loop_dimensions = [{has_iterator = true, has_static_range = false, iterator_path = "top.j", iterator_symbol = @root::@top::@top_body::@loop_scope::@j, iterator_type = !talos.integral<32, true, false, 31 : 0, int>}], node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.values", referenced_symbol = @root::@top::@top_body::@values, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> {}
            talos.sv.statement.wait <{node_id = 11 : i64}> {
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.values", referenced_symbol = @root::@top::@top_body::@values, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> {}
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.j", referenced_symbol = @root::@top::@top_body::@loop_scope::@j, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              }
              talos.sv.statement.empty <{node_id = 15 : i64}> {}
            }
          }
        }
      }
    }
  }
}

// foreach-loop variables are automatic and read-only (IEEE 1800-2023 12.7.3),
// so only this process writes the iterator and the wait takes its value
// instead of a reference. A resumed iteration waits on the index of its own
// iteration, never the initial activation's.
// CHECK-NOT: simulation.ref.alloc
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](%{{.*}}, %{{.*}} : i64, i64)
// CHECK: ^[[HEADER]]([[INDEX:%[^:]+]]: i64,
// CHECK: cf.cond_br %{{.*}}, ^[[BODY:bb[0-9]+]](
// CHECK: ^[[BODY]](
// CHECK: [[ITER:%.*]] = arith.trunci [[INDEX]] : i64 to i32
// CHECK: cf.cond_br %{{.*}}, ^{{bb[0-9]+}}({{.*}}), ^[[WAIT:bb[0-9]+]](
// CHECK: ^[[WAIT]](
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%{{.*}}, [[ITER]], %{{.*}}, %{{.*}} : !simulation.ref<!simulation.dynamic_array<i32>>, i32,
// CHECK-SAME: captures 2 : !simulation.observer<i1>
// CHECK: simulation.func private @observer_
// CHECK-SAME: %{{[^:]+}}: i32 {simulation.capture_kind = 2 : i32}) -> i1
// CHECK-NOT: talos.sv.

// -----

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @top_body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @values <{hierarchical_name = "top.values", lifetime = 1 : i32, name = "values", node_id = 5 : i64, semantic_type = !talos.assoc<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, !talos.integral<32, true, false, 31 : 0, int>, false>}> {}
        talos.sv.symbol.statement_block @loop_scope <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 6 : i64}> {
          talos.sv.symbol.iterator @j <{array_type = !talos.assoc<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, !talos.integral<32, true, false, 31 : 0, int>, false>, hierarchical_name = "top.j", index_method_name = "", is_const, name = "j", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.foreach_loop <{loop_dimensions = [{has_iterator = true, has_static_range = false, iterator_path = "top.j", iterator_symbol = @root::@top::@top_body::@loop_scope::@j, iterator_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}], node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.values", referenced_symbol = @root::@top::@top_body::@values, semantic_type = !talos.assoc<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, !talos.integral<32, true, false, 31 : 0, int>, false>}> {}
            talos.sv.statement.wait <{node_id = 11 : i64}> {
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.values", referenced_symbol = @root::@top::@top_body::@values, semantic_type = !talos.assoc<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, !talos.integral<32, true, false, 31 : 0, int>, false>}> {}
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.j", referenced_symbol = @root::@top::@top_body::@loop_scope::@j, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
              }
              talos.sv.statement.empty <{node_id = 15 : i64}> {}
            }
          }
        }
      }
    }
  }
}

// A four-state iterator does not fit a value capture: the wait keeps a
// reference. The same iterator allocation is restored through the loop
// header and body; a resumed iteration cannot use the initial activation's
// scratch register.
// CHECK-COUNT-1: [[ITER:%[0-9]+]] = simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>
// CHECK: cf.cond_br %{{.*}}, ^[[HEADER:bb[0-9]+]](%{{.*}}, %{{.*}}, %{{.*}}, [[ITER]], %{{.*}} :
// CHECK: ^[[HEADER]](%{{[^:]+}}: !simulation.logic<8>, %{{[^:]+}}: i1, %{{[^:]+}}: !simulation.assoc_array<!simulation.logic<8>, i32, false, false>, [[HEADER_ITER:%[^:]+]]: !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>,
// CHECK: cf.cond_br %{{.*}}, ^[[BODY:bb[0-9]+]]([[HEADER_ITER]] :
// CHECK: ^[[BODY]]([[BODY_ITER:%[^:]+]]: !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>):
// CHECK: simulation.ref.store {{.*}} to [[BODY_ITER]] :
// CHECK: ^[[WAIT:bb[0-9]+]]([[WAIT_ITER:%[^:]+]]: !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>):
// CHECK-NEXT: simulation.observer.bind @observer_{{[0-9_]+}} values(%{{[^,]+}}, [[WAIT_ITER]],
// CHECK-SAME: captures 2 : !simulation.observer<i1>
// CHECK: simulation.func private @observer_
// CHECK-SAME: !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 2 : i32}) -> i1
// CHECK-NOT: talos.sv.
