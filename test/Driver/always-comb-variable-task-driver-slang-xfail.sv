// XFAIL: *
// RUN: not %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 9.2.2.2: a variable that an always_comb assigns shall not be
// assigned by any other process. Slang v12.2 rejects an assignment in the
// other process but accepts one in a task that the process calls.
module top(input logic a, b, output logic v);
  always_comb v = a;
  task change();
    v = b;
  endtask
  initial #1 change();
endmodule
