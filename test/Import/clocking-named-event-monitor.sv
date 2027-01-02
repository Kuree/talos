// RUN: talos -emit-talos %s 2>/dev/null | FileCheck %s

// IEEE 1800-2023 14.10: a clocking block triggers its clocking block event in
// the Observed region. A named event as the clocking event occurs where it is
// triggered, so the block's own event, triggered by a monitor, stands for the
// clocking event: a ##0 or a drive can then ask whether it has occurred in
// this time step (14.11, 14.16).
module top;
  event ev;
  logic q;
  clocking cb @(ev); output q; endclocking
  default clocking cb;
  initial begin
    ##0;
    cb.q <= 1;
  end
endmodule

// CHECK: talos.sv.timing.cycle_delay <{{.*}}> attributes {{{.*}}clocking_event_monitor, clocking_event_path = "top.cb"
// CHECK: clocking_event_monitor, clocking_event_path = "top.cb"
