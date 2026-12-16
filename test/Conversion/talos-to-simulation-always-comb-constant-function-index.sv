// RUN: talos -emit-sim %s -o - | FileCheck %s
// RUN: talos --two-state -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 13.4.3: a constant function call is evaluated at
// elaboration time, so a select index or indexed part-select base computed
// from one is a constant expression (11.2.1) and its select a static prefix
// (11.5.3). Each always_comb writes one part and reads another of the same
// variable, so it waits on the part it reads (9.2.2.2.1). A two-state compile
// keeps the elaboration value, as it does for a parameter.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.ref.extract %arg1 from 0
// CHECK: simulation.ref.store
// CHECK: %[[READ1:.+]] = simulation.ref.extract %arg1 from 8
// CHECK-NEXT: simulation.suspend.change %[[READ1]]
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[READ2:.+]] = simulation.ref.subelement %arg1{{\[\[}}0]]
// CHECK: simulation.ref.subelement %arg1{{\[\[}}2]]
// CHECK-NEXT: simulation.ref.store
// CHECK-NEXT: simulation.suspend.change %[[READ2]]

module top;
  function automatic int ix(int i);
    return i;
  endfunction
  logic [31:0] p;
  logic [7:0] w[0:3];
  always_comb p[ix(0)*8 +: 8] = p[ix(1)*8 +: 8] + 1;
  always_comb w[ix(1) + 1] = w[ix(0) * 1] + 2;
endmodule
