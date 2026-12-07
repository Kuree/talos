// RUN: talos-opt %s '--lower-talos-to-sim=vpi=off opt-level=0' -verify-diagnostics

// IEEE 1800-2023 16.14.6.4 (lrm-2023.txt:31824–31835) assigns the
// procedural assertion queue to the outermost procedure scope. Synthetic
// semantic IR with two such externally disabled scopes must be diagnosed.
module {
  talos.sv.symbol.definition @def <{
    definition_kind = 0 : i32, hierarchical_name = "top",
    name = "top", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.instance @top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def
    }> {
      talos.sv.symbol.instance_body @body <{
        hierarchical_name = "top", name = "top", node_id = 3 : i64
      }> {
        talos.sv.symbol.statement_block @first <{
          block_kind = 0 : i32, hierarchical_name = "top.first",
          name = "first", node_id = 4 : i64
        }> {}
        talos.sv.symbol.statement_block @second <{
          block_kind = 0 : i32, hierarchical_name = "top.second",
          name = "second", node_id = 5 : i64
        }> {}
        talos.sv.symbol.procedural_block @work <{
          hierarchical_name = "top", node_id = 6 : i64,
          procedure_kind = 0 : i32
        }> {
          talos.sv.statement.block <{
            block_path = "top.first",
            block_symbol = @root::@top::@body::@first, node_id = 7 : i64
          }> {
            talos.sv.statement.empty <{node_id = 8 : i64}> {}
          }
          // expected-error @+1 {{procedure has multiple externally disabled outermost scopes}}
          talos.sv.statement.block <{
            block_path = "top.second",
            block_symbol = @root::@top::@body::@second, node_id = 9 : i64
          }> {
            talos.sv.statement.empty <{node_id = 10 : i64}> {}
          }
        }
        talos.sv.symbol.procedural_block @cancel <{
          hierarchical_name = "top", node_id = 11 : i64,
          procedure_kind = 0 : i32
        }> {
          talos.sv.statement.block <{node_id = 12 : i64}> {
            talos.sv.statement.list <{node_id = 13 : i64}> {
              talos.sv.statement.disable <{
                is_hierarchical = true, node_id = 14 : i64,
                target_path = "top.first",
                target_symbol = @root::@top::@body::@first
              }> {}
              talos.sv.statement.disable <{
                is_hierarchical = true, node_id = 15 : i64,
                target_path = "top.second",
                target_symbol = @root::@top::@body::@second
              }> {}
            }
          }
        }
      }
    }
  }
}
