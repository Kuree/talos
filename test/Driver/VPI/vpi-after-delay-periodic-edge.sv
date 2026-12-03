// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 4.4.3.2, 4.10 (Table 4-1), 38.36.2: a cbAfterDelay callback
// runs in Pre-Active, before the events of its time slot. The initial
// procedure's indexed write shares the generated clock loop's calendar with
// the runtime, and the callback at 25 falls on a rising edge of clk: it reads
// clk before the edge (0) and v before its update (2). The cbNBASynch
// callback it registers runs before the edge's NBA (4.4.3.3): clk is 1 and v
// still 2. The cbAfterDelay(0) that one registers runs in the same slot
// (38.36.2).
// CHECK: t=15 v=1 m=00
// CHECK-NEXT: delay t=25 clk=0 v=2
// CHECK-NEXT: t=25 v=2 m=a5
// CHECK-NEXT: nba t=25 clk=1 v=2
// CHECK-NEXT: zero t=25 clk=1
// CHECK-NEXT: t=35 v=3 m=a5

//--- design.sv
module top;
  logic clk = 0;
  logic [7:0] v = 0;
  logic [7:0] mem [4] = '{default: 0};
  always #5 clk = ~clk;
  always_ff @(posedge clk) v <= v + 8'd1;
  initial begin
    #12 @(negedge clk);
    mem[v[1:0]] = 8'ha5;
  end
  always @(posedge clk) $display("t=%0t v=%0d m=%h", $time, v, mem[2]);
  initial #40 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static int value(const char *name) {
  s_vpi_value bits = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &bits);
  return bits.value.integer;
}

static PLI_INT32 show(p_cb_data data) {
  vpi_printf("%s t=%u clk=%d v=%d\n", (char *)data->user_data,
             data->time->low, value("top.clk"), value("top.v"));
  return 0;
}

static void after(PLI_INT32 reason, PLI_UINT32 delay,
                  PLI_INT32 (*routine)(p_cb_data), const char *name) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, (PLI_BYTE8 *)name};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 zero(p_cb_data data) {
  vpi_printf("zero t=%u clk=%d\n", data->time->low, value("top.clk"));
  return 0;
}

static PLI_INT32 nba(p_cb_data data) {
  show(data);
  after(cbAfterDelay, 0, zero, 0);
  return 0;
}

static PLI_INT32 delay(p_cb_data data) {
  show(data);
  after(cbNBASynch, 0, nba, "nba");
  return 0;
}

static void startup(void) { after(cbAfterDelay, 25, delay, "delay"); }
void (*vlog_startup_routines[])(void) = {startup, 0};
