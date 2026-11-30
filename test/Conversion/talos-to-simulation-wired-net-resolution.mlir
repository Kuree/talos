// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"
} {
  talos.sv.symbol.definition @s0.unsupported_wired_resolution <{definition_kind = 0 : i32, hierarchical_name = "unsupported_wired_resolution", name = "unsupported_wired_resolution", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unsupported_wired_resolution <{hierarchical_name = "unsupported_wired_resolution", is_uninstantiated = false, name = "unsupported_wired_resolution", node_id = 3 : i64, referenced_path = "unsupported_wired_resolution", referenced_symbol = @s0.unsupported_wired_resolution}> {
      talos.sv.symbol.instance_body @s4.unsupported_wired_resolution <{hierarchical_name = "unsupported_wired_resolution", name = "unsupported_wired_resolution", node_id = 4 : i64}> {
        talos.sv.symbol.net @s5.value <{hierarchical_name = "unsupported_wired_resolution.value", is_implicit = false, name = "value", net_kind = 2 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s6.or_value <{hierarchical_name = "unsupported_wired_resolution.or_value", is_implicit = false, name = "or_value", net_kind = 3 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s7.triand_value <{hierarchical_name = "unsupported_wired_resolution.triand_value", is_implicit = false, name = "triand_value", net_kind = 5 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s8.trior_value <{hierarchical_name = "unsupported_wired_resolution.trior_value", is_implicit = false, name = "trior_value", net_kind = 6 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s9.tri0_value <{hierarchical_name = "unsupported_wired_resolution.tri0_value", is_implicit = false, name = "tri0_value", net_kind = 7 : i32, node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s10.tri1_value <{hierarchical_name = "unsupported_wired_resolution.tri1_value", is_implicit = false, name = "tri1_value", net_kind = 8 : i32, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s11.supply0_value <{hierarchical_name = "unsupported_wired_resolution.supply0_value", is_implicit = false, name = "supply0_value", net_kind = 10 : i32, node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s12.supply1_value <{hierarchical_name = "unsupported_wired_resolution.supply1_value", is_implicit = false, name = "supply1_value", net_kind = 11 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s13.trireg_value <{hierarchical_name = "unsupported_wired_resolution.trireg_value", is_implicit = false, name = "trireg_value", net_kind = 9 : i32, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
      }
    }
  }
}

// IEEE 1800-2017 6.6.3: triand and trior are exact aliases of wand and wor.
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.value" {{.*}}resolution_kind = 3 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.or_value" {{.*}}resolution_kind = 4 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.triand_value" {{.*}}resolution_kind = 3 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.trior_value" {{.*}}resolution_kind = 4 : i32
// IEEE 1800-2017 6.6.5, 6.6.6, and 28.15 define the implicit pull and supply
// strengths carried by these net types.
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.tri0_value" {{.*}}resolution_kind = 5 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.tri1_value" {{.*}}resolution_kind = 6 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.supply0_value" {{.*}}resolution_kind = 7 : i32
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.supply1_value" {{.*}}resolution_kind = 8 : i32
// IEEE 1800-2017 6.6.4: an unqualified trireg stores charge indefinitely
// with the default medium charge strength.
// CHECK-DAG: simulation.net.decl {{[0-9]+}} {{.*}} hierarchy "unsupported_wired_resolution.trireg_value" {{.*}}resolution_kind = 9 : i32
