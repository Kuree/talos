// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=PLAIN
// RUN: talos -O3 -DOFF -emit-sim %s -o - | FileCheck %s --check-prefix=OFF

// IEEE 1800-2023 21.2.3: only $monitoroff turns the display off. A design that
// doesn't call it has no test of the monitor flag.
module top;
  int a;
  initial begin
    $monitor("%0d", a);
    #1 a = 1;
`ifdef OFF
    $monitoroff;
`endif
    #1 $finish(0);
  end
endmodule

// PLAIN-NOT: simulation.monitor.enabled
// PLAIN: simulation.monitor.current
// PLAIN-NOT: simulation.monitor.enabled
// OFF: simulation.monitor.enabled
