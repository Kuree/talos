// RUN: talos -emit-sim %s -o - | FileCheck %s

// Both real and string clocks keep direct clock trackers; signed-zero writes
// are filtered at publication rather than in a clocking monitor
// (IEEE 1800-2023 6.12, 9.4.2, 14.10).

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-DAG: simulation.clocking_output.track change %{{.+}} width 64 : !simulation.ref<f64>
// CHECK-DAG: simulation.clocking_output.track change %{{.+}} width 64 : !simulation.ref<!simulation.string>
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.clocking_block_event.pending change %{{.+}} width 64 descriptors [{{[0-9]+}}] : !simulation.ref<f64>
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.clocking_block_event.pending change %{{.+}} width 64 descriptors [{{[0-9]+}}] : !simulation.ref<f64>
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.clocking_block_event.pending change %{{.+}} width 64 descriptors [{{[0-9]+}}] : !simulation.ref<!simulation.string>

module top;
  real r;
  string s;
  default clocking cbr @(r); endclocking
  clocking cbs @(s); endclocking
  initial begin @(cbr); r = 1.0; @(cbr); end
  initial begin #1; ##0; end
  initial begin @(cbs); s = "a"; @(cbs); end
endmodule
