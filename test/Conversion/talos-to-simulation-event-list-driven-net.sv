// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 6.6, 14.16: a process that drives a net through a
// clocking block watches the net's resolved value, not its own driver, in an
// event list, a repeated event control and an iff condition as well.

module top;
  bit c;
  wire [1:0] q;
  int y;
  clocking cb @(posedge c);
    output q;
  endclocking
  initial begin
    cb.q <= 2'b10;
    @(q[1] or negedge c);
    y = repeat (2) @(posedge q[0]) 7;
    @(posedge c iff q[1]);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: simulation.suspend.any {{.*}} edges [0, 2] {{.*}} : !simulation.net<!simulation.logic<1>>, !simulation.ref<i1>
// CHECK-DAG: simulation.suspend.clock_set {{.*}} <{repeat_event}> : !simulation.net<!simulation.logic<1>>, i64
// CHECK-DAG: simulation.suspend.edge_iff posedge {{.*}} : !simulation.ref<i1>, !simulation.net<!simulation.logic<1>>
