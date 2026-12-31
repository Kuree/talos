// RUN: talos-opt %s --lower-talos-to-sim='opt-level=0' | FileCheck %s

// A select of a concatenation or of a packed assignment pattern drives the bits
// of the operands that it names and that exist (IEEE 1800-2023 10.3.2, 11.5.1).
!bit = !talos.integral<1, false, true, 0 : 0, logic>
!three = !talos.ranged_packed_array<2 : 0 x !bit>
!four = !talos.ranged_packed_array<3 : 0 x !bit>
!eight = !talos.ranged_packed_array<7 : 0 x !bit>
!twelve = !talos.integral<12, false, true, 11 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!pair = !talos.source_aggregate<"$unit", true, false, false, true, true, false, 8, 8, 8, 0, [
  {name = "x", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !four},
  {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !four}]>

module attributes {
  coverage.language_version = 2023 : i32,
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.parts <{definition_kind = 0 : i32, hierarchical_name = "parts", name = "parts", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.parts <{hierarchical_name = "parts", is_uninstantiated = false, name = "parts", node_id = 3 : i64, referenced_path = "parts", referenced_symbol = @s0.parts}> {
      talos.sv.symbol.instance_body @s4.parts <{hierarchical_name = "parts", name = "parts", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "parts", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.net @s5.a <{hierarchical_name = "parts.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !four}> {
        }
        talos.sv.symbol.net @s5.b <{hierarchical_name = "parts.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !four}> {
        }
        talos.sv.symbol.net @s5.c <{hierarchical_name = "parts.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !four}> {
        }
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "parts", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !eight}> attributes {is_signed = false} {
            talos.sv.expression.range_select <{node_id = 10 : i64, selection_kind = 0 : i32, semantic_type = !eight}> attributes {is_signed = false} {
              talos.sv.expression.concatenation <{node_id = 11 : i64, semantic_type = !twelve}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "parts.a", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.a, semantic_type = !four}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "parts.b", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.b, semantic_type = !four}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "parts.c", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.c, semantic_type = !four}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "9", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.integer_literal <{constant_value = "8'b01011010", node_id = 17 : i64, semantic_type = !eight}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.continuous_assign @s9 <{hierarchical_name = "parts", node_id = 18 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !three}> attributes {is_signed = false} {
            talos.sv.expression.range_select <{node_id = 20 : i64, selection_kind = 0 : i32, semantic_type = !three}> attributes {is_signed = false} {
              talos.sv.expression.concatenation <{node_id = 21 : i64, semantic_type = !twelve}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "parts.a", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.a, semantic_type = !four}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "parts.b", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.b, semantic_type = !four}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "parts.c", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.c, semantic_type = !four}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "13", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "11", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.integer_literal <{constant_value = "3'b001", node_id = 27 : i64, semantic_type = !three}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.continuous_assign @s10 <{hierarchical_name = "parts", node_id = 28 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !three}> attributes {is_signed = false} {
            talos.sv.expression.range_select <{node_id = 30 : i64, selection_kind = 0 : i32, semantic_type = !three}> attributes {is_signed = false} {
              talos.sv.expression.simple_assignment_pattern <{node_id = 31 : i64, semantic_type = !pair}> attributes {is_signed = false} {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, semantic_type = !four}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "parts.a", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.a, semantic_type = !four}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 101 : i64, semantic_type = !four}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !four}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "parts.b", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.b, semantic_type = !four}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 103 : i64, semantic_type = !four}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.integer_literal <{constant_value = "3'b001", node_id = 36 : i64, semantic_type = !three}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.continuous_assign @s11 <{hierarchical_name = "parts", node_id = 37 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !four}> attributes {is_signed = false} {
            talos.sv.expression.range_select <{node_id = 39 : i64, selection_kind = 0 : i32, semantic_type = !four}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "parts.c", referenced_symbol = @s1.$root::@s3.parts::@s4.parts::@s5.c, semantic_type = !four}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "9", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 42 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.integer_literal <{constant_value = "4'b0001", node_id = 43 : i64, semantic_type = !four}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.net.decl [[A:[0-9]+]] in {{.*}}"parts.a"
// CHECK-DAG: simulation.net.decl [[B:[0-9]+]] in {{.*}}"parts.b"
// CHECK-DAG: simulation.net.decl [[C:[0-9]+]] in {{.*}}"parts.c"

// {a, b, c}[9:2]
// CHECK: simulation.driver.decl 0 {{.*}}drives [[C]] {{.*}}driven_low = 2 : i64, driven_width = 2 : i64
// CHECK-NEXT: simulation.driver.decl 1 {{.*}}drives [[B]] {{.*}}driven_low = 0 : i64, driven_width = 4 : i64
// CHECK-NEXT: simulation.driver.decl 2 {{.*}}drives [[A]] {{.*}}driven_low = 0 : i64, driven_width = 2 : i64

// {a, b, c}[13:11] has one bit.
// CHECK-NEXT: simulation.driver.decl 3 {{.*}}drives [[A]] {{.*}}driven_low = 3 : i64, driven_width = 1 : i64

// pair'{a, b}[5:3]
// CHECK-NEXT: simulation.driver.decl 4 {{.*}}drives [[B]] {{.*}}driven_low = 3 : i64, driven_width = 1 : i64
// CHECK-NEXT: simulation.driver.decl 5 {{.*}}drives [[A]] {{.*}}driven_low = 0 : i64, driven_width = 2 : i64

// c[9:6] does not exist. Its driver has no bits.
// CHECK-NEXT: simulation.driver.decl 6 {{.*}}drives [[C]] {{.*}}driven_low = 0 : i64, driven_width = 0 : i64
// CHECK-NOT: simulation.driver.decl
