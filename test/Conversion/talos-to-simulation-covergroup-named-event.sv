// RUN: %talos --std=1800-2023 -emit-talos %s | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 19.3, 19.4, 15.5.5.1: named-event covergroup primaries lower
// to an event-primary observer binding (`schedule.event_primary`) and a
// `simulation.covergroup.clock_event.register` with edge 0 (Change), both alone
// and combined with `iff` or packed edge clauses.

// CHECK: simulation.func private @{{[^ ]*}}$clocking_event_primary.{{[0-9]+}}({{.*}}: !simulation.event
// CHECK: simulation.event.triggered
// CHECK: simulation.func private @{{[^ ]*}}$covergroup_event.{{[0-9]+}}(
// CHECK-SAME: !simulation.class_handle<
// CHECK: simulation.managed.load {{.*}} -> !simulation.event
// CHECK: simulation.observer.bind @{{[^ ]*}}$clocking_event_primary.{{[0-9]+}} values({{.*}} : !simulation.event, !simulation.event) captures 1 {schedule.event_primary} : !simulation.observer<i1>
// CHECK: simulation.covergroup.clock_event.register {{.*}} conditions 0 edges [0] indices [-1]

// CHECK: simulation.func private @{{[^ ]*}}$clocking_event_primary.{{[0-9]+}}({{.*}}: !simulation.event
// CHECK: simulation.event.triggered
// CHECK: simulation.observer.bind @{{[^ ]*}}$clocking_event_primary.{{[0-9]+}} values({{.*}} : !simulation.event, !simulation.event) captures 1 {schedule.event_primary} : !simulation.observer<i1>
// CHECK: simulation.covergroup.clock_event.register {{.*}} conditions 1 edges [0, 1] indices [0, -1]

class Holder;
  event ev;
  int x;
  covergroup cg @(ev);
    cp: coverpoint x;
  endgroup
  function new();
    cg = new;
  endfunction
endclass

module top;
  event e;
  bit clk, en;
  int b;

  covergroup cg_compound @(e iff en or posedge clk);
    cp: coverpoint b;
  endgroup

  cg_compound g;
  Holder h;

  initial begin
    g = new;
    h = new;
    -> e;
    -> h.ev;
  end
endmodule
