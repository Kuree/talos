// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/top.sv %t/plugin.so -o %t/top
// RUN: %t/top | FileCheck %s --match-full-lines

// The concurrent assertion makes generated code and the runtime share one
// calendar. An assignment that the runtime queued because a VPI client watched
// its variable takes place before the later ones that generated code captured,
// also when the client has removed its callback in between, and also for other
// variables: the callback of cmd sees the assignment that was executed before
// that of cmd, not the one after it (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: narrow=2 wide=2
// CHECK-NEXT: seen first=7 last=0
// CHECK-NEXT: first=7 last=7

//--- top.sv
module top;
  bit clk, kick;
  bit [2:0] cmd;
  bit [7:0] narrow, first, last;
  bit [255:0] wide;
  always #2 clk = ~clk;
  assert property (@(posedge clk) 1);
  always @(posedge clk)
    if ($time == 2) begin
      narrow <= 1;
      wide <= 1;
      cmd = 4;
      kick = 1;
    end else begin
      first <= 7;
      cmd <= 5;
      last <= 7;
    end
  always @(posedge kick) begin
    narrow <= 2;
    wide <= 2;
  end
  initial begin
    cmd = 3;
    #3 $display("narrow=%0d wide=%0d", narrow, wide);
    #4 $display("first=%0d last=%0d", first, last);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle narrow, wide, first, last, callbacks[2];

static vpiHandle watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSuppressTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data data = {cbValueChange, routine, object, &time, &value};
  return vpi_register_cb(&data);
}

static int read(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static PLI_INT32 changed(p_cb_data data) { return 0; }

static PLI_INT32 command(p_cb_data data) {
  switch (data->value->value.integer) {
  case 3:
    callbacks[0] = watch(narrow, changed);
    callbacks[1] = watch(wide, changed);
    break;
  case 4:
    vpi_remove_cb(callbacks[0]);
    vpi_remove_cb(callbacks[1]);
    break;
  case 5:
    vpi_printf("seen first=%d last=%d\n", read(first), read(last));
  }
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  narrow = vpi_handle_by_name((PLI_BYTE8 *)"top.narrow", 0);
  wide = vpi_handle_by_name((PLI_BYTE8 *)"top.wide", 0);
  first = vpi_handle_by_name((PLI_BYTE8 *)"top.first", 0);
  last = vpi_handle_by_name((PLI_BYTE8 *)"top.last", 0);
  watch(vpi_handle_by_name((PLI_BYTE8 *)"top.cmd", 0), command);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
