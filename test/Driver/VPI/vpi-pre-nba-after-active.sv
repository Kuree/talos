// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --nba-queue=generic %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// At each clock edge the process alternates between Active and Inactive work
// eight times, and each change of a makes the compiled counter ready. All of
// this precedes the callbacks at 15 and, in the Pre-NBA region, at 25, which
// still sees the q of the edge at 15 (IEEE 1800-2023 4.4.2.3, 4.4.3.3, 4.5,
// 38.36.2). A return to the compiled schedule for the counter does not run a
// callback.

// CHECK: 6 n=8 step=8 bad=0{{$}}
// CHECK-NEXT: synch 15 n=16 step=16{{$}}
// CHECK-NEXT: 16 n=16 step=16 bad=0{{$}}
// CHECK-NEXT: pre 25 n=24 step=24 q=2{{$}}
// CHECK-NEXT: 26 n=24 step=24 bad=0{{$}}

//--- design.sv
module top;
  bit clk, a;
  int n, step, q, bad;
  always #5 clk = ~clk;
  always @(posedge clk) q <= q + 1;
  always @(a) n++;
  initial begin
    repeat (3) begin
      @(posedge clk);
      repeat (8) begin
        a = !a;
        #0 step++;
        if (n != step) bad++;
      end
    end
  end
  initial begin
    #6;
    repeat (3) begin
      $display("%0t n=%0d step=%0d bad=%0d", $time, n, step, bad);
      #10;
    end
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
static int get(char *name) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name(name, 0), &value);
  return value.value.integer;
}
static void at(int reason, PLI_INT32 (*routine)(p_cb_data), unsigned delay) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data data = {reason, routine, 0, &time, 0, 0, 0};
  vpi_register_cb(&data);
}
static PLI_INT32 pre(p_cb_data data) {
  vpi_printf("pre %u n=%d step=%d q=%d\n", data->time->low, get("top.n"),
             get("top.step"), get("top.q"));
  return 0;
}
static PLI_INT32 synch(p_cb_data data) {
  vpi_printf("synch %u n=%d step=%d\n", data->time->low, get("top.n"),
             get("top.step"));
  at(cbNBASynch, pre, 10);
  return 0;
}
static void startup(void) { at(cbReadWriteSynch, synch, 15); }
void (*vlog_startup_routines[])(void) = {startup, 0};
