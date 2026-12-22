// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2023 25.9: the body that types a virtual interface is no instance,
// so its typedef belongs to no scope: `top` and `top.i` each have the one they
// declare. `x` has the type of `v.p`, which names that of the instance.
// CHECK: simulation.vpi_typespec.decl @[[TOP:[^ ]+]] {{.*}} hierarchy "top.e_t"
// CHECK: simulation.vpi_typespec.decl @[[INSTANCE:[^ ]+]] {{.*}} hierarchy "top.i.e_t"
// CHECK-NOT: hierarchy "top.ifc.e_t"
// CHECK: simulation.vpi_enum_const.decl 0 enum @[[TOP]] ordinal 0 name "A"
// CHECK-NEXT: simulation.vpi_enum_const.decl 1 enum @[[TOP]] ordinal 1 name "B"
// CHECK-NEXT: simulation.vpi_enum_const.decl 2 enum @[[INSTANCE]] ordinal 0 name "A"
// CHECK-NEXT: simulation.vpi_enum_const.decl 3 enum @[[INSTANCE]] ordinal 1 name "B"
// CHECK-NOT: simulation.vpi_enum_const.decl
// CHECK: simulation.storage.decl {{.*}} hierarchy "top.x" {{.*}}typedefAliases = [@[[INSTANCE]]]

module attributes {coverage.language_version = 2023 : i32, talos.enum_domains = [{names = ["A", "B"], type = !talos.enum<"top.e_t", !talos.integral<1, false, false, 0 : 0, bit>>, values = ["1'b0", "1'b1"]}, {names = ["A", "B"], type = !talos.enum<"top.i.e_t", !talos.integral<1, false, false, 0 : 0, bit>>, values = ["1'b0", "1'b1"]}, {names = ["A", "B"], type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>, values = ["1'b0", "1'b1"]}]} {
  talos.sv.symbol.definition @ifc <{definition_kind = 1 : i32, hierarchical_name = "ifc", name = "ifc", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @anon <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @top_4 <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_5 <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.enum_value @A <{constant_value = "1'b0", hierarchical_name = "top.e_t.A", name = "A", node_id = 6 : i64, semantic_type = !talos.enum<"top.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 0 : i64} {
        }
        talos.sv.symbol.enum_value @B <{constant_value = "1'b1", hierarchical_name = "top.e_t.B", name = "B", node_id = 7 : i64, semantic_type = !talos.enum<"top.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 0 : i64} {
        }
        talos.sv.type.type_alias @e_t <{hierarchical_name = "top.e_t", name = "e_t", node_id = 8 : i64, semantic_type = !talos.enum<"top.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@e_t], path = array<i64>}]} {
        }
        talos.sv.symbol.instance @i <{hierarchical_name = "top.i", is_uninstantiated = false, name = "i", node_id = 9 : i64, referenced_path = "ifc", referenced_symbol = @ifc}> {
          talos.sv.symbol.instance_body @ifc_10 <{hierarchical_name = "top.i", name = "ifc", node_id = 10 : i64}> attributes {virtual_interface_identity = @root::@top_5::@i} {
            talos.sv.symbol.enum_value @A_11 <{constant_value = "1'b0", hierarchical_name = "top.i.e_t.A", name = "A", node_id = 11 : i64, semantic_type = !talos.enum<"top.i.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 1 : i64} {
            }
            talos.sv.symbol.enum_value @B_12 <{constant_value = "1'b1", hierarchical_name = "top.i.e_t.B", name = "B", node_id = 12 : i64, semantic_type = !talos.enum<"top.i.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 1 : i64} {
            }
            talos.sv.type.type_alias @e_t_13 <{hierarchical_name = "top.i.e_t", name = "e_t", node_id = 13 : i64, semantic_type = !talos.enum<"top.i.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@ifc_10::@e_t_13], path = array<i64>}]} {
            }
            talos.sv.symbol.variable @p <{hierarchical_name = "top.i.p", lifetime = 1 : i32, name = "p", node_id = 14 : i64, semantic_type = !talos.enum<"top.i.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@ifc_10::@e_t_13], path = array<i64>}]} {
            }
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 15 : i64, semantic_type = !talos.virtual_interface<@root::@top_5::@i, "">}> {
        }
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 16 : i64, semantic_type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@ifc_18::@e_t_17], path = array<i64>}]} {
        }
        talos.sv.symbol.instance_body @ifc_18 <{hierarchical_name = "top.ifc", name = "ifc", node_id = 17 : i64}> attributes {is_virtual_interface_type_instance = true, virtual_interface_identity = @root::@top_5::@i} {
          talos.sv.symbol.enum_value @A_19 <{constant_value = "1'b0", hierarchical_name = "top.ifc.e_t.A", name = "A", node_id = 18 : i64, semantic_type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 2 : i64} {
          }
          talos.sv.symbol.enum_value @B_20 <{constant_value = "1'b1", hierarchical_name = "top.ifc.e_t.B", name = "B", node_id = 19 : i64, semantic_type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 2 : i64} {
          }
          talos.sv.type.type_alias @e_t_17 <{hierarchical_name = "top.ifc.e_t", name = "e_t", node_id = 20 : i64, semantic_type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@ifc_18::@e_t_17], path = array<i64>}]} {
          }
          talos.sv.symbol.variable @p_21 <{hierarchical_name = "top.ifc.p", lifetime = 1 : i32, name = "p", node_id = 21 : i64, semantic_type = !talos.enum<"top.ifc.e_t", !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@root::@top_5::@ifc_18::@e_t_17], path = array<i64>}]} {
          }
        }
      }
    }
  }
}
