// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/watch.c -I%resource_dir/include -o %t/watch.so
// RUN: timeout 600 talos -O3 --vpi=read --execution-tier=native %t/design.sv %t/watch.so -o %t/sim
// RUN: timeout 300 %t/sim > %t/out
// RUN: FileCheck %s < %t/out

// A clock watch hands the slot to the runtime. A change in the asynchronous
// disable condition then interrupts the coordinator before it drains the slot.
// CHECK: clock=1
// CHECK-NEXT: clock=0
// CHECK-NEXT: clock=1
// CHECK-NEXT: clock=0
// CHECK-NEXT: clock=1
// CHECK-NEXT: clock=0
// CHECK-NEXT: count=3

//--- design.sv
module top;
  bit clk = 0, driver = 0;
  wire reset = driver;
  bit [7:0] count;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) driver = !driver;
  assert property (@(posedge clk) disable iff (reset) 1 |-> ##3 0)
    else $fatal(1, "pending attempt was not cancelled");
  initial begin
    #32 $display("count=%0d", count);
    $finish;
  end
endmodule

//--- watch.c
#include <stddef.h>
#include <stdlib.h>
#include <vpi_user.h>

static PLI_INT32 changed(p_cb_data event) {
  vpi_printf("clock=%d\n", event->value->value.integer);
  return 0;
}

static PLI_INT32 start(p_cb_data event) {
  (void)event;
  vpiHandle clock = vpi_handle_by_name("top.clk", NULL);
  s_vpi_time time = {.type = vpiSuppressTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data watch = {.reason = cbValueChange, .cb_rtn = changed,
                     .obj = clock, .time = &time, .value = &value};
  if (!clock || !vpi_register_cb(&watch))
    exit(1);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  if (!vpi_register_cb(&callback))
    exit(1);
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
