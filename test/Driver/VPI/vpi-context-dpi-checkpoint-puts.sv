// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --mlir-timing %t/design.sv %t/plugin.so -o %t/sim 2> %t/timing
// RUN: FileCheck %s --check-prefix=PLAN < %t/timing
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag

// IEEE 1800-2023 35.5.3: a context import "can access (read or write) any
// SystemVerilog data objects by calling VPI", and its call "is a barrier for
// SystemVerilog compiler optimizations". With writable VPI its callers stay
// in the generated schedule: the call is a kernel checkpoint, or a call
// inside the always #4 actor, and each vpiNoDelay put "shall be set to the
// passed value with no delay" (38.34):
// - w1: the put overwrites the block's blocking write (10.4.1), and the block
//   reads the put value after the call.
// - v2: a read before the call sees the old value, a read after it the put.
// - v3: an always_comb reader (9.2.2.2) and an @(v3) waiter (9.4.2) wake in
//   the same time slot.
// - v4: the block's nonblocking update (10.4.2) lands after the put.
// - v5: the same from a delay-controlled always procedure.

// PLAN-NOT: DPI reentrancy
// PLAN: talos native eligibility: eligible=1 fully_eligible=1
// PLAN-NOT: DPI reentrancy

// CHECK: t=10 1 w1=100,100 v2=0,0 v3=90,91,1 v4=0 v5=8,9,59,2
// CHECK-NEXT: t=20 2 w1=101,101 v2=0,3 v3=91,92,2 v4=1 v5=9,10,58,3
// CHECK-NEXT: t=30 3 w1=102,102 v2=3,6 v3=88,89,3 v4=2 v5=10,11,57,4
// CHECK-NEXT: t=40 4 w1=103,103 v2=6,9 v3=89,90,4 v4=3 v5=11,12,56,5
// CHECK-NEXT: t=50 5 w1=104,104 v2=9,12 v3=94,95,5 v4=4 v5=12,13,63,6

// DIAG: talos-signal-diagnostics
// DIAG-SAME: aot_fallbacks=0 aot_checkpoints={{[1-9][0-9]*}}

//--- design.sv
module top;
  import "DPI-C" context function int put(input int site, input int value);
  logic clk = 0;
  always #5 clk = !clk;
  logic [7:0] cnt = 0;
  always_ff @(posedge clk) cnt <= cnt + 1;
  logic [7:0] w1, o1;
  always_ff @(posedge clk) begin
    w1 = cnt;
    void'(put(1, 32'(cnt) + 100));
    o1 <= w1;
  end
  logic [7:0] v2 = 0, a2, b2;
  always_ff @(posedge clk) begin
    a2 <= v2;
    void'(put(2, 32'(cnt) * 3));
    b2 <= v2;
  end
  logic [7:0] v3 = 0, c3;
  always_comb c3 = v3 + 1;
  int n3 = 0;
  always @(v3) n3++;
  always_ff @(posedge clk) void'(put(3, 32'(cnt) ^ 8'h5a));
  logic [7:0] v4 = 0;
  always_ff @(posedge clk) begin
    v4 <= cnt;
    void'(put(4, 8'hee));
  end
  logic [7:0] v5 = 0, c5 = 0, r5;
  int n5 = 0;
  always #4 begin
    void'(put(5, 32'(cnt) + 7));
    c5 = v5 + 1;
  end
  always_comb r5 = v5 ^ 8'h33;
  always @(v5) n5++;
  always @(negedge clk)
    $strobe("t=%0t %0d w1=%0d,%0d v2=%0d,%0d v3=%0d,%0d,%0d v4=%0d v5=%0d,%0d,%0d,%0d",
            $time, cnt, w1, o1, a2, b2, v3, c3, n3, v4, v5, c5, r5, n5);
  initial #53 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"

int put(int site, int value) {
  static const char *names[] = {"", "top.w1", "top.v2", "top.v3", "top.v4",
                                "top.v5"};
  s_vpi_value v = {vpiIntVal};
  v.value.integer = value & 0xff;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)names[site], 0), &v, 0,
                vpiNoDelay);
  return 0;
}
