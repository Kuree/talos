// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-range-sync-probe.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +puts +show=count,wide > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=SYNC < %t.diag

// A 256-bit nonblocking update (IEEE 1800-2023 10.4.2, lrm-2023.txt:16120)
// with X and Z bits, of a value VPI puts feed (38.34, lrm-2023.txt:73564),
// commits in the NBA region while the planes are apart. VPI reads it at the
// next callback (38.15, lrm-2023.txt:71845) and the design reads it at the
// next falling edge, both planes of every word, as the bytecode tier reads
// it.
// CHECK: sv t=10 wide=xxxxxxxxxxxxxxzzzzzzzzzzzzzzzz0000000000000000000000000000000000
// CHECK-NEXT: put in=5a
// CHECK-NEXT: vpi t=16 count=02 wide=xxxxxxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b
// CHECK-NEXT: sv t=20 wide=xxxxxxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b
// CHECK-NEXT: vpi t=26 count=03 wide=xxxxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58
// CHECK-NEXT: sv t=30 wide=xxxxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58
// CHECK-NEXT: put in=5b
// CHECK-NEXT: vpi t=36 count=04 wide=xxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b5858
// CHECK-NEXT: sv t=40 wide=xxxxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b5858
// CHECK-NEXT: vpi t=46 count=05 wide=xxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f
// CHECK-NEXT: sv t=50 wide=xxxxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f
// CHECK-NEXT: put in=5c
// CHECK-NEXT: vpi t=56 count=06 wide=xxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f59
// CHECK-NEXT: sv t=60 wide=xxxxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f59
// CHECK-NEXT: vpi t=66 count=07 wide=xxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f595a
// CHECK-NEXT: sv t=70 wide=xxzzzzzzzzzzzzzzzz00000000000000000000000000000000005b58585f595a
// SYNC: talos-range-sync ranged={{[1-9][0-9]*}} whole=

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  logic [7:0] count = 0, in = 0;
  logic [255:0] wide = {64'hx, 64'hz, 128'h0};

  always #5 clk = !clk;
  always @(posedge clk) begin
    count <= count + 1;
    wide <= {wide[247:0], in ^ count};
  end
  always @(negedge clk)
    $display("sv t=%0t wide=%h", $time, wide);
  initial begin
    #75 $finish;
  end
endmodule
