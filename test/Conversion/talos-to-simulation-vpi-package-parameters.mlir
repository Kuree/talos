// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare --mlir-disable-threading -o %t.serial
// RUN: talos-opt %s --talos-sim-prepare --mlir-disable-threading=false -o %t.parallel
// RUN: diff %t.serial %t.parallel
// RUN: FileCheck %s < %t.parallel
// RUN: talos-opt %s --talos-sim-prepare --mlir-disable-threading=false -o %t.repeat
// RUN: diff %t.parallel %t.repeat
// Parallel payload preparation must preserve exact wide four-state constants,
// parameter metadata, symbol numbering, and source-order VPI traversal.

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.package @uvm_pkg <{hierarchical_name = "uvm_pkg",
        name = "uvm_pkg", node_id = 1 : i64}> {
      talos.sv.symbol.parameter @max_width <{constant_value = "1536",
          hierarchical_name = "uvm_pkg::UVM_HDL_MAX_WIDTH",
          is_local_param, name = "UVM_HDL_MAX_WIDTH", node_id = 2 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {} loc("uvm_pkg.sv":12:17)
      talos.sv.symbol.parameter @wide <{constant_value = "68'hdabc_x123_4567_89ab",
          hierarchical_name = "uvm_pkg::WIDE_FOUR_STATE",
          name = "WIDE_FOUR_STATE", node_id = 3 : i64,
          semantic_type = !talos.integral<68, false, true, 67 : 0, logic>
      }> {} loc("uvm_pkg.sv":13:17)
      // Non-packed values stay out of this production slice; they must not
      // acquire a bogus state-backed parameter object.
      talos.sv.symbol.parameter @text <{constant_value = "hello",
          hierarchical_name = "uvm_pkg::TEXT", name = "TEXT",
          node_id = 4 : i64, semantic_type = !talos.string
      }> {}
      talos.sv.symbol.parameter @direct <{constant_value = "6'h2a",
          has_explicit_range, hierarchical_name = "uvm_pkg::DIRECT_RANGE",
          is_local_param, name = "DIRECT_RANGE", node_id = 5 : i64,
          semantic_type = !talos.ranged_packed_array<9 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>
      }> {}
    } loc("uvm_pkg.sv":1:1)
  }
}

// CHECK-DAG: simulation.vpi_object.anchor @[[PKG:__talos_vpi_anchor_[0-9]+]] id {{[0-9]+}} type 600 in 0 {{.*}}hierarchy "uvm_pkg" debug "uvm_pkg"
// CHECK-DAG: simulation.vpi_object.anchor @[[MAX:__talos_vpi_anchor_[0-9]+]] id {{[0-9]+}} type 41 in 0 parent @[[PKG]] {{.*}}hierarchy "uvm_pkg::UVM_HDL_MAX_WIDTH" debug "UVM_HDL_MAX_WIDTH" {{.*}}immutable_value = #simulation.frozen_constant<value = [1536 : i32, 0 : i32], isSigned = true> : i32{{.*}}vpi_type = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false{{.*}}vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 70 : i32, value = true>]>
// CHECK-DAG: simulation.vpi_object.anchor @[[WIDE:__talos_vpi_anchor_[0-9]+]] id {{[0-9]+}} type 41 in 0 parent @[[PKG]] {{.*}}hierarchy "uvm_pkg::WIDE_FOUR_STATE" debug "WIDE_FOUR_STATE" {{.*}}immutable_value = #simulation.frozen_constant<{{.*}}isSigned = false> : !simulation.logic<68>{{.*}}vpi_type = #simulation.vpi_type<kind = logic, isSigned = false, isFourState = true{{.*}}
// CHECK-DAG: simulation.vpi_object.anchor @[[DIRECT:__talos_vpi_anchor_[0-9]+]] id {{[0-9]+}} type 41 in 0 parent @[[PKG]] {{.*}}hierarchy "uvm_pkg::DIRECT_RANGE" debug "DIRECT_RANGE" {{.*}}has_explicit_parameter_range{{.*}}immutable_value = #simulation.frozen_constant<{{.*}}isSigned = false> : !simulation.packed_array<9 : 4 x !simulation.logic<1>>{{.*}}vpi_type = #simulation.vpi_type<kind = packed_array{{.*}}range = [9, 4]{{.*}}vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 70 : i32, value = true>]>
// CHECK-NOT: hierarchy "uvm_pkg::TEXT"
