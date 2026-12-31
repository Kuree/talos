// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A function takes and returns a tagged value. A nonblocking assignment
// snapshots the result and keeps its tag together with the queue (10.4.2).
!int = !talos.integral<32, true, false, 31 : 0, int>
!u = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "Q", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.queue<!int, 0>},
  {name = "N", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>

module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 4 : i64, semantic_type = !u}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 5 : i64, semantic_type = !u}> {}
        talos.sv.symbol.subroutine @f <{hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @root::@i::@body::@f::@result, semantic_type = !talos.subroutine<(!u) -> !u, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.f.v", referenced_symbol = @root::@i::@body::@f::@v, semantic_type = !u}> {}
          }
          talos.sv.symbol.formal_argument @v <{direction = 0 : i32, hierarchical_name = "top.f.v", name = "v", node_id = 9 : i64, semantic_type = !u}> {}
          talos.sv.symbol.variable @result <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 10 : i64, semantic_type = !u}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 13 : i64, semantic_type = !u}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.y", referenced_symbol = @root::@i::@body::@y, semantic_type = !u}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 15 : i64, referenced_path = "top.f", referenced_symbol = @root::@i::@body::@f, semantic_type = !u, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.x", referenced_symbol = @root::@i::@body::@x, semantic_type = !u}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.container.clone
// CHECK: simulation.call
// CHECK: simulation.container.clone
// CHECK: simulation.reference_path.aggregate_slice
// CHECK: simulation.reference_path.nba.enqueue
