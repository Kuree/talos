// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.16: a zero-skew drive executed in the time step of its
// clocking event matures in that step's Re-NBA region. Through a virtual
// interface, the clocking block's clock is the clock member of whichever
// instance the handle selects, which the wake-up on clk cannot name
// statically. The drive asks the runtime whether that clock had its event
// earlier in the time step, so the root initializer tracks the clock member of
// every instance from time zero.
// Descriptors 2 and 4 are the clk ports of instances i and j.
// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: %[[ICLK:.+]] = simulation.context.storage %arg0{{\[}}2{{\]}} : !simulation.ref<i1>
// CHECK: %[[JCLK:.+]] = simulation.context.storage %arg0{{\[}}4{{\]}} : !simulation.ref<i1>
// CHECK: simulation.clocking_output.track posedge %[[ICLK]] width 1
// CHECK-NEXT: simulation.clocking_output.track posedge %[[JCLK]] width 1
// CHECK-LABEL: $clocking_output
// CHECK: %[[CURRENT:.+]] = simulation.clocking_output.current posedge %{{.+}} width 1 descriptors {{\[}}2, 4{{\]}}
// CHECK-NEXT: cf.cond_br %[[CURRENT]]

interface ifc(input bit clk);
  int o;
  clocking cb @(posedge clk); output o; endclocking
endinterface

module top;
  bit clk = 0, clk2 = 0;
  ifc i(clk);
  ifc j(clk2);
  virtual ifc vif = i;
  initial begin @(posedge clk); vif.cb.o <= 1; end
endmodule
