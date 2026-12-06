// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

`timescale 1ns / 1ns

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): under --vpi=full VPI may give a
// gate without delays some. A call in a gate's terminal can run foreign code
// inside the gate's own evaluation (a DPI import, 35.5.3, lrm-2023.txt:64213,
// or a calltf, 36.8.3, lrm-2023.txt:65053), so `calls` can get its delays
// between evaluating its input and driving its output. It reads them from
// zero-initialized delay cells at the drive, after the call. `plain` cannot
// run foreign code while it evaluates: it drives plainly, marked as its site.
module top(input a, output y, u);
  function automatic logic pass(logic v);
    return v;
  endfunction
  buf calls(y, pass(a));
  not plain(u, a);
endmodule

// CHECK: simulation.storage.decl [[RISE:[0-9]+]] in 1 : i64 design hierarchy "[[CALLS:[_a-z0-9]+]].$vpi_delay_cell_0" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.storage.decl {{[0-9]+}} in 1 : i64 design hierarchy "[[CALLS]].$vpi_delay_cell_1" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.storage.decl {{[0-9]+}} in 1 : i64 design hierarchy "[[CALLS]].$vpi_delay_cell_2" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @[[CALLS]] {{.*}}hierarchy "top.calls"
// CHECK-NOT: vpi_delay_site_drivers
// CHECK-SAME: simulation.vpi_delay_cells = array<i64: [[RISE]], {{[0-9]+}}, {{[0-9]+}}>
// CHECK: simulation.vpi_object.anchor {{.*}}hierarchy "top.plain"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: simulation.vpi_delay_site_drivers = array<i64: {{[0-9]+}}, 0>
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.vpi_delay_cells
// CHECK: simulation.call @unit_0(
// CHECK-COUNT-3: simulation.ref.load %{{.*}} : !simulation.ref<i64> -> i64
// CHECK: simulation.driver.drive_inertial
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.driver.drive %{{.*}} {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
