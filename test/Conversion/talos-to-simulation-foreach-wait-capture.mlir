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
// CHECK: cf.br ^[[RETRY:bb[0-9]+]]({{.*}}, [[ITER]] : i64, i64, i32)
// CHECK: ^[[RETRY]]({{.*}}, [[KEY:%[0-9]+]]: i32):
// CHECK: [[WIDE:%.*]] = arith.extsi [[KEY]] : i32 to i64
// CHECK: simulation.container.read {{.*}}, [[WIDE]]
// CHECK: cf.cond_br {{.*}}, ^[[WAIT:bb[0-9]+]]({{.*}}, [[KEY]] : i64, i64, i32)
// CHECK: ^[[WAIT]]({{.*}}, [[SAVED:%[0-9]+]]: i32):
// CHECK: simulation.suspend.any {{.*}}, [[SAVED]] edges [0, 0] to ^[[RETRY]]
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

// An associative array's four-state iterator also crosses the suspension
// as a value. Both the initial test and retries use the same key (12.7.3).
// CHECK: ^[[HEADER:bb[0-9]+]]([[INDEX:%[0-9]+]]: !simulation.logic<8>,
// CHECK: cf.cond_br {{.*}}, ^[[RETRY:bb[0-9]+]]({{.*}}, [[INDEX]] :
// CHECK: ^[[RETRY]]({{.*}}, [[KEY:%[0-9]+]]: !simulation.logic<8>):
// CHECK: cf.cond_br {{.*}}, ^[[READ:bb[0-9]+]](%{{[0-9]+}}, [[KEY]],
// CHECK: ^[[WAIT:bb[0-9]+]]({{.*}}, [[SAVED:%[0-9]+]]: !simulation.logic<8>):
// CHECK: simulation.suspend.any {{.*}}, [[SAVED]] edges [0, 0] to ^[[RETRY]]
// CHECK: ^[[READ]]({{.*}}, [[CURRENT:%[0-9]+]]: !simulation.logic<8>,
// CHECK: simulation.assoc.read {{.*}}, [[CURRENT]]
// CHECK: cf.cond_br {{.*}}, ^[[WAIT]]({{.*}}, [[CURRENT]] :
// CHECK-NOT: talos.sv.
