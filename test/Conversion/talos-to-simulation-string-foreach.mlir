// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.string_foreach <{
    definition_kind = 0 : i32, hierarchical_name = "string_foreach",
    name = "string_foreach", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {}
    talos.sv.symbol.instance @s3.string_foreach <{
      hierarchical_name = "string_foreach", is_uninstantiated = false,
      name = "string_foreach", node_id = 3 : i64,
      referenced_path = "string_foreach",
      referenced_symbol = @s0.string_foreach
    }> {
      talos.sv.symbol.instance_body @s4.string_foreach <{
        hierarchical_name = "string_foreach", name = "string_foreach",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.text <{
          hierarchical_name = "string_foreach.text", lifetime = 1 : i32,
          name = "text", node_id = 5 : i64,
          semantic_type = !talos.string
        }> {}
        talos.sv.symbol.variable @s6.last_index <{
          hierarchical_name = "string_foreach.last_index", lifetime = 1 : i32,
          name = "last_index", node_id = 6 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.statement_block @s7 <{
          block_kind = 0 : i32, hierarchical_name = "string_foreach",
          node_id = 7 : i64
        }> {
          talos.sv.symbol.iterator @s8.index <{
            array_type = !talos.string,
            hierarchical_name = "string_foreach.index",
            index_method_name = "", is_const, name = "index",
            node_id = 8 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {}
        }
        talos.sv.symbol.procedural_block @s9 <{
          hierarchical_name = "string_foreach", node_id = 9 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.foreach_loop <{
              loop_dimensions = [{has_iterator = true, has_static_range = false, iterator_path = "string_foreach.index", iterator_symbol = @s1.$root::@s4.string_foreach::@s7::@s8.index, iterator_type = !talos.integral<32, true, false, 31 : 0, int>}],
              node_id = 11 : i64
            }> {
              talos.sv.expression.named_value <{
                node_id = 12 : i64, referenced_path = "string_foreach.text",
                referenced_symbol = @s1.$root::@s3.string_foreach::@s4.string_foreach::@s5.text,
                semantic_type = !talos.string
              }> {}
              talos.sv.statement.expression_statement <{
                node_id = 13 : i64
              }> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32, node_id = 14 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {
                  talos.sv.expression.named_value <{
                    node_id = 15 : i64,
                    referenced_path = "string_foreach.last_index",
                    referenced_symbol = @s1.$root::@s3.string_foreach::@s4.string_foreach::@s6.last_index,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                  talos.sv.expression.named_value <{
                    node_id = 16 : i64,
                    referenced_path = "string_foreach.index",
                    referenced_symbol = @s1.$root::@s3.string_foreach::@s4.string_foreach::@s7::@s8.index,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[TEXT:.*]] = simulation.ref.load {{.*}} : !simulation.ref<!simulation.string> -> !simulation.string
// CHECK: %[[LENGTH:.*]] = simulation.string.length %[[TEXT]] : (!simulation.string) -> i64
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](%{{.*}} : i64)
// CHECK: ^[[HEADER]](%[[INDEX:.*]]: i64):
// CHECK: %[[MORE:.*]] = arith.cmpi ult, %[[INDEX]], %[[LENGTH]] : i64
// CHECK: cf.cond_br %[[MORE]]
// CHECK: %[[NARROW_INDEX:.*]] = arith.trunci %[[INDEX]] : i64 to i32
// CHECK: simulation.ref.store %[[NARROW_INDEX]]
// CHECK-NOT: talos.sv.
