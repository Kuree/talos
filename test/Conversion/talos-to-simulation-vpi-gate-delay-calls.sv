// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

`timescale 1ns / 1ns

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): under --vpi=full VPI may give a
// gate without delays some. A context import in a gate's terminal can call
// VPI inside the gate's own evaluation (35.5.3, lrm-2023.txt:64300), here
// through an HDL function, so `foreign` can get its delays between evaluating
// its input and driving its output. It reads them from zero-initialized delay
// cells at the drive, after the call. A noncontext import touches only its
// actual arguments (lrm-2023.txt:64297), and an HDL function without imports
// runs no foreign code: `noncontext`, `calls` and `plain` drive plainly, each
// marked as its site.
module top(input a, output x, n, y, u);
  import "DPI-C" context function logic context_pass(logic v);
  import "DPI-C" function logic noncontext_pass(logic v);
  function automatic logic via(logic v);
    return context_pass(v);
  endfunction
  function automatic logic pass(logic v);
    return v;
  endfunction
  buf foreign(x, via(a));
  buf noncontext(n, noncontext_pass(a));
  buf calls(y, pass(a));
  not plain(u, a);
endmodule

// CHECK: simulation.storage.decl [[RISE:[0-9]+]] in 1 : i64 design hierarchy "[[FOREIGN:[_a-z0-9]+]].$vpi_delay_cell_0" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.storage.decl {{[0-9]+}} in 1 : i64 design hierarchy "[[FOREIGN]].$vpi_delay_cell_1" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.storage.decl {{[0-9]+}} in 1 : i64 design hierarchy "[[FOREIGN]].$vpi_delay_cell_2" {{.*}}{simulation.initial_value = 0 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @[[FOREIGN]] {{.*}}hierarchy "top.foreign"
// CHECK-NOT: vpi_delay_site_drivers
// CHECK-SAME: simulation.vpi_delay_cells = array<i64: [[RISE]], {{[0-9]+}}, {{[0-9]+}}>
// CHECK-NOT: vpi_delay_cells
// CHECK: simulation.vpi_object.anchor {{.*}}hierarchy "top.noncontext"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: simulation.vpi_delay_site_drivers = array<i64: {{[0-9]+}}, 0>
// CHECK: simulation.vpi_object.anchor {{.*}}hierarchy "top.calls"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: simulation.vpi_delay_site_drivers = array<i64: {{[0-9]+}}, 0>
// CHECK: simulation.vpi_object.anchor {{.*}}hierarchy "top.plain"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: simulation.vpi_delay_site_drivers = array<i64: {{[0-9]+}}, 0>
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: simulation.vpi_delay_cells
// CHECK: simulation.call @unit_2(
// CHECK-COUNT-3: simulation.ref.load %{{.*}} : !simulation.ref<i64> -> i64
// CHECK: simulation.driver.drive_inertial
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.dpi.call "noncontext_pass"
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.driver.drive %{{.*}} {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.call @unit_3(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.driver.drive %{{.*}} {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
