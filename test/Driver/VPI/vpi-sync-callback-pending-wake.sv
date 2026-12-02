// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_sync_callback_pending_wake.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.4.2, 38.36.2: a callback registered mid-run that observes
// the running state (here a cbReadWriteSynch) turns the generated schedule's
// static fanout off. A procedure waiting on posedge go, armed through that
// fanout alone, must still wake when go rises in the same slot, before the
// Post-NBA callback runs, which then reads the slot's committed NBA (a=2).
module top;
  logic [7:0] cnt = 0, a = 0;
  logic go = 0;
  initial begin #3 go = 1; #3 go = 0; #3 go = 1; end
  always @(posedge go) begin
    cnt = cnt + 8'd1;
    a <= cnt;
    $display("posedge t=%0t cnt=%0d", $time, cnt);
  end
  initial #20 $finish;
  final $display("final cnt=%0d a=%0d", cnt, a);
endmodule

// CHECK: posedge t=3 cnt=1
// CHECK: pre-active t=9
// CHECK-NEXT: posedge t=9 cnt=2
// CHECK-NEXT: rwsync t=9 cnt=2 a=2
// CHECK-NEXT: final cnt=2 a=2
