// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 10.3: an element of an unpacked array of nets is a legal
// continuous-assignment lvalue. Each assignment gets its own driver covering
// that element's run of the array, addressed by provenance span rather than
// packed width -- an unpacked array has no packed width at all. `n[1]` is the
// array's first element in declaration order, so it holds the lower run.

module {
  talos.sv.symbol.definition @s0.net_array_driver <{definition_kind = 0 : i32, hierarchical_name = "net_array_driver", name = "net_array_driver", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.net_array_driver <{hierarchical_name = "net_array_driver", is_uninstantiated = false, name = "net_array_driver", node_id = 3 : i64, referenced_path = "net_array_driver", referenced_symbol = @s0.net_array_driver}> {
      talos.sv.symbol.instance_body @s4.net_array_driver <{hierarchical_name = "net_array_driver", name = "net_array_driver", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s5.n <{hierarchical_name = "net_array_driver.n", is_implicit = false, name = "n", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "net_array_driver.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {
        }
        talos.sv.symbol.continuous_assign @s7 <{hierarchical_name = "net_array_driver", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
            talos.sv.expression.element_select <{node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "net_array_driver.n", referenced_symbol = @s1.$root::@s3.net_array_driver::@s4.net_array_driver::@s5.n, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "net_array_driver.d", referenced_symbol = @s1.$root::@s3.net_array_driver::@s4.net_array_driver::@s6.d, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "net_array_driver", node_id = 13 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
            talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "net_array_driver.n", referenced_symbol = @s1.$root::@s3.net_array_driver::@s4.net_array_driver::@s5.n, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "net_array_driver.d", referenced_symbol = @s1.$root::@s3.net_array_driver::@s4.net_array_driver::@s6.d, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.net.decl [[NET:[0-9]+]] in {{[0-9]+}} : !simulation.unpacked_array<1 : 0 x !simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK-SAME: hierarchy "net_array_driver.n"

// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[NET]] {{.*}} <{driven_low = 0 : i64, driven_width = 2 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[NET]] {{.*}} <{driven_low = 2 : i64, driven_width = 2 : i64}>
