// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-range-sync-probe.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +lease=6 +show=count,twice,history > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=SYNC < %t.diag

// A cbNextSimTime registration ("before execution of events in the next
// event queue", IEEE 1800-2023 38.36.2, lrm-2023.txt:74377) is a live
// observation: the runtime serves reads from planes kept apart while one is
// registered and rejoins them after the last. Reads in and after the lease
// see the simulation value (38.15, lrm-2023.txt:71845), X bits included, as
// the bytecode tier reads it.
// CHECK: next t=15 count=01 twice=02 history=xxxxxxxxxxxxxxxxxxxxxx00
// CHECK-NEXT: next t=16 count=02 twice=04 history=xxxxxxxxxxxxxxxxxxxx0001
// CHECK-NEXT: vpi t=16 count=02 twice=04 history=xxxxxxxxxxxxxxxxxxxx0001
// CHECK-NEXT: next t=20 count=02 twice=04 history=xxxxxxxxxxxxxxxxxxxx0001
// CHECK-NEXT: next t=25 count=02 twice=04 history=xxxxxxxxxxxxxxxxxxxx0001
// CHECK-NEXT: next t=26 count=03 twice=06 history=xxxxxxxxxxxxxxxxxx000102
// CHECK-NEXT: vpi t=26 count=03 twice=06 history=xxxxxxxxxxxxxxxxxx000102
// CHECK-NEXT: next t=30 count=03 twice=06 history=xxxxxxxxxxxxxxxxxx000102
// CHECK-NEXT: vpi t=36 count=04 twice=08 history=xxxxxxxxxxxxxxxx00010203
// CHECK-NEXT: vpi t=46 count=05 twice=0a history=xxxxxxxxxxxxxx0001020304
// CHECK-NEXT: vpi t=56 count=06 twice=0c history=xxxxxxxxxxxx000102030405
// CHECK-NEXT: vpi t=66 count=07 twice=0e history=xxxxxxxxxx00010203040506
// CHECK-NEXT: sv count=07 twice=0e history=xxxxxxxxxx00010203040506
// SYNC: talos-range-sync ranged={{[1-9][0-9]*}} whole=

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  logic [7:0] count = 0, twice;
  logic [95:0] history = 'x;

  always #5 clk = !clk;
  always @(posedge clk) begin
    count <= count + 1;
    history <= {history[87:0], count};
  end
  assign twice = count * 2;
  initial begin
    #75 $display("sv count=%h twice=%h history=%h", count, twice, history);
    $finish;
  end
endmodule
