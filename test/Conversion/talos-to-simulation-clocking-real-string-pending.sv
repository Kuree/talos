// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 14.10, 14.11: clocking blocks whose clocking event is
// a change of a real or string variable track that clock from time zero and
// query clocking_block_event.pending / clocking_block_event.occurred just like
// packed clocks.

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-DAG: simulation.clocking_output.track change %{{.+}} width 64 : !simulation.ref<f64>
// CHECK-DAG: simulation.clocking_output.track change %{{.+}} width 64 : !simulation.ref<!simulation.string>

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.clocking_block_event.pending change %{{.+}} width 64 descriptors [{{[0-9]+}}] : !simulation.ref<f64>

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.clocking_block_event.occurred change %{{.+}} width 64 descriptors [{{[0-9]+}}] : !simulation.ref<f64>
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
