// RUN: not talos %s -o %t.exe 2>&1 | FileCheck %s

// A disable of the label may clear the attempt that waits in the queue (IEEE
// 1800-2023 16.14.6.4), which a monitor without a queue would miss.

module top;
  logic clock, a, off;
  // CHECK: initial-labelled-assertion-error.sv":[[@LINE+1]]:{{.*}} error: procedural concurrent assertion attempts currently require
  initial label: assert property (@(posedge clock) disable iff (off) a |=> a);
  initial #0 disable label;
endmodule
