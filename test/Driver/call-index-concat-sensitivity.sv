// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// Continuous assignments, net initializers, input ports and @* wait for all
// operands that a run-time index call can select (IEEE 1800-2023 4.9.1, 4.9.6,
// 9.4.2.2, 10.3.1, 10.3.2, 23.3.3). Only always_comb and always_latch take
// the elaborated index for their longest static prefix (9.2.2.2.1, 11.5.3).
module sink(input wire b, output wire y);
  assign y = b;
endmodule

module top;
  function int held(int n);
    if (n > 0) held = n;
  endfunction
  function automatic int shown(int n);
    $write("C");
    return n;
  endfunction

  bit hi, lo, en;
  bit [1:0] a;
  wire ya, yp;
  wire yn = en & {a[1], a[0]}[held(0)];
  assign ya = en & {hi, lo}[held(0)];
  sink u(en & {hi, lo}[held(0)], yp);

  bit ys, yc;
  int comb_hits;
  always @* ys = {hi, lo}[held(0)];
  always_comb begin
    yc = {hi, lo}[shown(0)];
    comb_hits++;
  end

  initial begin
    #1 void'(held(1));
    #1 en = 1;
    #1 hi = 1;
    a[1] = 1;
    #1 $display(" hi1 %b %b %b %b %b %0d", ya, yn, yp, ys, yc, comb_hits);
    hi = 0;
    a[1] = 0;
    #1 $display(" hi0 %b %b %b %b %b %0d", ya, yn, yp, ys, yc, comb_hits);
    lo = 1;
    #1 $display(" lo1 %b %0d", yc, comb_hits);
  end
  // CHECK: C hi1 1 1 1 1 0 1
  // CHECK-NEXT: hi0 0 0 0 0 0 1
  // CHECK-NEXT: C lo1 1 2
endmodule
