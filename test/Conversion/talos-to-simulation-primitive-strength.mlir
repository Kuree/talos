// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.primitive_strength <{definition_kind = 0 : i32, hierarchical_name = "primitive_strength", name = "primitive_strength", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.primitive_strength <{hierarchical_name = "primitive_strength", is_uninstantiated = false, name = "primitive_strength", node_id = 3 : i64, referenced_path = "primitive_strength", referenced_symbol = @s0.primitive_strength}> {
      talos.sv.symbol.instance_body @s4.primitive_strength <{hierarchical_name = "primitive_strength", name = "primitive_strength", node_id = 4 : i64}> {
        talos.sv.symbol.net @s5.value <{hierarchical_name = "primitive_strength.value", is_implicit = false, name = "value", net_kind = 12 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s12.pull1 <{hierarchical_name = "primitive_strength.pull1", is_implicit = false, name = "pull1", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s13.pull0 <{hierarchical_name = "primitive_strength.pull0", is_implicit = false, name = "pull0", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s22.supply_pull1 <{hierarchical_name = "primitive_strength.supply_pull1", is_implicit = false, name = "supply_pull1", net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s6 <{drive_strength0 = 2 : i32, drive_strength1 = 3 : i32, hierarchical_name = "primitive_strength", node_id = 6 : i64}> attributes {primitive_name = "bufif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "primitive_strength.value", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s5.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
          }
          talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
        talos.sv.symbol.primitive_instance @s14 <{hierarchical_name = "primitive_strength", node_id = 14 : i64}> attributes {primitive_name = "pullup", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "primitive_strength.pull1", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s12.pull1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.primitive_instance @s23 <{drive_strength0 = 3 : i32, drive_strength1 = 0 : i32, hierarchical_name = "primitive_strength", node_id = 23 : i64}> attributes {primitive_name = "pullup", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "primitive_strength.supply_pull1", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s22.supply_pull1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.primitive_instance @s18 <{drive_strength0 = 3 : i32, drive_strength1 = 1 : i32, hierarchical_name = "primitive_strength", node_id = 18 : i64}> attributes {primitive_name = "pulldown", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "primitive_strength.pull0", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s13.pull0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
        // A multi-output gate has one assignment expression per output.
        // vpiSize counts only the non-assignment input terminals.
        talos.sv.symbol.primitive_instance @s60.multi <{hierarchical_name = "primitive_strength.multi", name = "multi", node_id = 60 : i64}> attributes {primitive_name = "buf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "primitive_strength.value", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s5.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 63 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 64 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "primitive_strength.value", referenced_symbol = @s1.$root::@s3.primitive_strength::@s4.primitive_strength::@s5.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 66 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 67 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
          }
        }
      }
    }
  }
}

// IEEE 1800-2017 28.12.2 requires an uncertain conditional-gate output to
// retain L/H ranges. The low and high polarity banks encode those ranges with
// asymmetric high-impedance strengths.
// CHECK: simulation.vpi_object.anchor {{.*}} type 21 {{.*}} hierarchy "primitive_strength.multi" debug "multi" {{.*}}primitive_input_count = 1 : i64
// CHECK: simulation.net.decl {{[0-9]+}} in {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: resolution_kind = 2 : i32
// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: strength0 = 5 : i32
// CHECK-SAME: strength1 = 0 : i32
// CHECK-SAME: simulation.strength_bank = 0 : i32
// CHECK-SAME: simulation.strength_group = [[GROUP:[0-9]+]] : i64
// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: strength0 = 0 : i32
// CHECK-SAME: strength1 = 3 : i32
// CHECK-SAME: simulation.strength_bank = 1 : i32
// CHECK-SAME: simulation.strength_group = [[GROUP]] : i64
// IEEE 1800-2017 28.3.2 and 28.10: an unspecified pull source uses pull
// strength for both declaration polarities; only the driven polarity matters,
// and an explicit pulldown strength0 replaces that polarity.
// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: strength0 = 5 : i32
// CHECK-SAME: strength1 = 5 : i32
// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: strength0 = 5 : i32
// CHECK-SAME: strength1 = 7 : i32
// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: strength0 = 3 : i32
// CHECK-SAME: strength1 = 5 : i32
// CHECK: simulation.driver.drive
// CHECK-SAME: schedule.defer_net_resolution
// CHECK: simulation.driver.drive
// CHECK: simulation.logic.constant true, false
// CHECK: simulation.driver.drive
// CHECK: simulation.logic.constant true, false
// CHECK: simulation.driver.drive
// CHECK: simulation.logic.constant false, false
// CHECK: simulation.driver.drive
