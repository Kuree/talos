// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A rejected strength-only pulse cancels its pending deadline, and a new
// strength target replaces an earlier pending deadline rather than reusing it,
// for both fixed and dynamic delays (IEEE 1800-2023 21.2.1.4, 28.16).

`timescale 1ns/1ns
module top;
  logic strong_en = 0, pull_en = 0;
  wire #(5, 7, 9) n;
  assign (weak1, weak0) n = 1'b1;
  assign (strong1, strong0) n = strong_en ? 1'b1 : 1'bz;
  assign (pull1, pull0) n = pull_en ? 1'b1 : 1'bz;

  int lag = 5;
  bit dyn_en = 0;
  wire #lag d;
  assign (weak1, weak0) d = 1'b0;
  assign (strong1, strong0) d = dyn_en ? 1'b0 : 1'bz;

  initial begin
    #8 $monitor("M %0d %v %v", $time, n, d);
    #2 strong_en = 1; dyn_en = 1;
    #2 strong_en = 0; dyn_en = 0;
    #1 lag = 7;
    #1 strong_en = 1; dyn_en = 1;
    #2 $display("D %0d %v %v", $time, n, d);
    #4 $display("D %0d %v %v", $time, n, d);
    #2 $display("D %0d %v %v", $time, n, d);
    #2 dyn_en = 0;
    #4 pull_en = 1;
    #2 strong_en = 0;
    #2 pull_en = 0;
    #4 $display("D %0d %v %v", $time, n, d);
    #2 $display("D %0d %v %v", $time, n, d);
  end

  initial begin
    #8 @(n) $display("unexpected n event");
  end
  initial begin
    #8 @(d) $display("unexpected d event");
  end
endmodule

// CHECK:      M 8 We1 We0
// CHECK-NEXT: D 16 We1 We0
// CHECK-NEXT: M 19 St1 We0
// CHECK-NEXT: D 20 St1 We0
// CHECK-NEXT: M 21 St1 St0
// CHECK-NEXT: D 22 St1 St0
// CHECK-NEXT: M 31 St1 We0
// CHECK-NEXT: D 36 St1 We0
// CHECK-NEXT: M 37 We1 We0
// CHECK-NEXT: D 38 We1 We0
// CHECK-NOT:  unexpected
