// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A delayed net that only receives from unidirectional MOS switches applies its
// own delay to strength-only changes and rejects shorter strength pulses (IEEE
// 1800-2023 28.7, 28.16).

`timescale 1ns/1ns
module top;
  bit more = 0, on = 1, src_strong = 0;
  wire src, src2;
  wire #5 a, b, c;
  assign (weak0, weak1) src = 1'b1;
  nmos m(a, src, on);
  nmos #1 n(b, src, on);
  assign (strong0, strong1) a = more ? 1'b1 : 1'bz;
  assign (strong0, strong1) b = more ? 1'b1 : 1'bz;

  // Also when the strength change arrives through the switch itself.
  assign (weak0, weak1) src2 = 1'b1;
  assign (strong0, strong1) src2 = src_strong ? 1'b1 : 1'bz;
  rnmos r(c, src2, on);

  initial begin
    #8 $monitor("%0d %v %v %v", $time, a, b, c);
    #2 more = 1; src_strong = 1;
    #10 more = 0; src_strong = 0;
    #10 more = 1; src_strong = 1;
    #2 more = 0; src_strong = 0;
    #8;
  end
endmodule

// CHECK:      8 We1 We1 Me1
// CHECK-NEXT: 15 St1 St1 Pu1
// CHECK-NEXT: 25 We1 We1 Me1
// CHECK-NOT:  St1
// CHECK-NOT:  Pu1
