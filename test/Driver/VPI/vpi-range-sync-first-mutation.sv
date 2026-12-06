// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-range-sync-probe.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --two-state --vpi=full %s %t.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +mutate +show=count,bus,q > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=SYNC < %t.diag

// The first VPI put (IEEE 1800-2023 38.34, vpiNoDelay, lrm-2023.txt:73564)
// separates the runtime's two-state planes from the generated ones for
// good. From then on an import refreshes only the words generated code and
// the runtime's own generated-plane stores may have changed. vpi_get_value
// "shall retrieve the simulation value" (38.15, lrm-2023.txt:71845): actor
// writes, and a wor net whose drivers combine "when any of the drivers is
// 1" (6.6.3, lrm-2023.txt:5382) after the put, read current, as the
// bytecode tier reads them.
// CHECK: put in=5a
// CHECK-NEXT: vpi t=16 count=02 bus=a5 q=5a
// CHECK-NEXT: vpi t=26 count=03 bus=5a q=a5
// CHECK-NEXT: vpi t=36 count=04 bus=a5 q=5a
// CHECK-NEXT: vpi t=46 count=05 bus=5a q=a5
// CHECK-NEXT: vpi t=56 count=06 bus=a5 q=5a
// CHECK-NEXT: vpi t=66 count=07 bus=5a q=a5
// CHECK-NEXT: sv count=07 bus=5a q=a5 pad=1
// The bootstrap and periodic handoffs can use at most 20 whole copies.
// The ranged imports together copy fewer words than pad's 128.
// SYNC: talos-range-sync ranged={{[1-9][0-9]*}} whole={{([0-9]|1[0-9]|20)}} open={{[0-9]+}} overflow=0 words={{[0-9]+}} ranged_words={{[1-9][0-9]?}}{{$}}

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  logic [7:0] count = 0, in = 0, q = 0;
  logic sel = 0;
  // 128 words no ranged import copies: only the final display reads them.
  bit [8191:0] pad = '1;
  wor [7:0] bus;
  assign bus = sel ? in : 0;
  assign bus = sel ? 0 : ~in;

  always #5 clk = !clk;
  always @(posedge clk) begin
    count <= count + 1;
    sel <= !sel;
    q <= bus;
  end
  initial begin
    #75 $display("sv count=%h bus=%h q=%h pad=%b", count, bus, q, &pad);
    $finish;
  end
endmodule
