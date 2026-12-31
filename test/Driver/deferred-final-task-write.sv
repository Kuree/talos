// RUN: talos -O3 %s -o %t && not %t 2>&1 | FileCheck %s

// IEEE 1800-2023 16.4, 4.4.2.9. Even an unread variable cannot be
// written in the Postponed region. Check when the action matures.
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

// CHECK: error: {{.*}}task 'update' changes 'top.unused' during a final assertion
