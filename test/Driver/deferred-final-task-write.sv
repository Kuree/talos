// RUN: not talos -O3 -emit-sim %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 16.4, 4.4.2.9. Even an unread variable cannot be
// written in the Postponed region. Check before optimization.
module top;
  int unused;
  task automatic update(int v);
    unused = v;
  endtask
  task automatic report(int value);
    update(value);
  endtask
  initial assert final (1) report(7);
endmodule

// CHECK: error: 'simulation.ref.store' op is not permitted in a read-only postponed code unit
