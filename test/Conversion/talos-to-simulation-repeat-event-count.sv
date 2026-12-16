// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.5: a repeat event control counts every occurrence of its
// event, several at the same simulation time included, even of one signal.
// The waiting process records them until it runs again, so a program's
// update helper, which waits in the Reactive region, also counts the edges
// that occur in the Active region set before it runs. A value live across the
// wait, such as the control of a named block, is threaded through it. A class
// property is no signal the runtime records, so its wait counts once per
// resumption.

class C;
  bit m;
endclass

module top;
  bit s, a, b, c;
  C o;
  program p;
    initial begin
      a <= repeat (2) @(edge s) 1;
      #12;
    end
  endprogram
  initial begin : blk
    b = repeat (2) @(edge s) 1;
    $display("b");
  end
  initial #3 disable blk;
  initial c = repeat (2) @(posedge o.m) 1;
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[CONTROL:.+]] = simulation.control.enter
// CHECK: cf.br ^[[WAIT1:bb[0-9]+]](%{{.+}}, %[[CONTROL]] : i64, !simulation.control)
// CHECK: ^{{bb[0-9]+}}(%[[LEAVING:.+]]: !simulation.control):
// CHECK: simulation.control.leave %[[LEAVING]]
// CHECK: ^[[WAIT1]](%[[COUNT1:.+]]: i64, %[[HELD1:.+]]: !simulation.control):
// CHECK-NEXT: simulation.suspend.clock_set %{{.+}}, %[[COUNT1]], %[[HELD1]] conditions 0 edges [3] indices [-1] site [[SITE1:[0-9]+]] to ^[[DRAIN1:bb[0-9]+]] <{repeat_event}>
// CHECK-NEXT: ^[[DRAIN1]](%{{.+}}: i64, %{{.+}}: !simulation.control):
// CHECK-NEXT: simulation.assert.clock_occurrence.consume %arg0 site [[SITE1]]
// CHECK: math.ctpop

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.suspend.clock_set
// CHECK: simulation.managed.watch field
// CHECK-NOT: simulation.suspend.clock_set
// CHECK: simulation.suspend.observe
// CHECK-NOT: simulation.suspend.clock_set

// CHECK-LABEL: simulation.func private @unit_3.$nba_event
// CHECK-SAME: domain = 1 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK: simulation.nba.enqueue
// CHECK: simulation.suspend.clock_set %{{.+}}, %{{.+}} conditions 0 edges [3] indices [-1] site [[SITE2:[0-9]+]] to ^{{bb[0-9]+}} <{repeat_event}>
// CHECK-NEXT: ^{{bb[0-9]+}}(%{{.+}}: i64):
// CHECK-NEXT: simulation.assert.clock_occurrence.consume %arg0 site [[SITE2]]
// CHECK: math.ctpop
