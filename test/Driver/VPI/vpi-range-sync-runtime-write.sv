// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-range-sync-probe.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --two-state --vpi=full %s %t.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +puts +show=clk,in,q,r > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=SYNC < %t.diag

// Runtime writes to separated two-state planes: VPI puts of `in` (IEEE
// 1800-2023 38.34, vpiNoDelay, lrm-2023.txt:73564) that the next native
// clock edge samples, and the runtime's own edges of the periodic clock.
// Each reaches both the generated code and later VPI reads (38.15,
// lrm-2023.txt:71845), as in the bytecode tier.
// CHECK: put in=5a
// CHECK-NEXT: vpi t=16 clk=1 in=5a q=5a r=01
// CHECK-NEXT: vpi t=26 clk=1 in=5a q=5a r=5b
// CHECK-NEXT: put in=5b
// CHECK-NEXT: vpi t=36 clk=1 in=5b q=5b r=5b
// CHECK-NEXT: vpi t=46 clk=1 in=5b q=5b r=5c
// CHECK-NEXT: put in=5c
// CHECK-NEXT: vpi t=56 clk=1 in=5c q=5c r=5c
// CHECK-NEXT: vpi t=66 clk=1 in=5c q=5c r=5d
// CHECK-NEXT: sv in=5c q=5c r=5d pad=1
// The bootstrap and periodic handoffs can use at most 23 whole copies.
// The ranged imports together copy fewer words than pad's 128.
// SYNC: talos-range-sync ranged={{[1-9][0-9]*}} whole={{([0-9]|1[0-9]|2[0-3])}} open={{[0-9]+}} overflow=0 words={{[0-9]+}} ranged_words={{[1-9][0-9]?}}{{$}}

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  bit [7:0] in, q, r;
  // 128 words no ranged import copies: only the final display reads them.
  bit [8191:0] pad = '1;

  always #5 clk = !clk;
  always @(posedge clk) begin
    q <= in;
    r <= q + 1;
  end
  initial begin
    #75 $display("sv in=%h q=%h r=%h pad=%b", in, q, r, &pad);
    $finish;
  end
endmodule
