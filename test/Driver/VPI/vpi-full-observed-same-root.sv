// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib -I%resource_dir/include %t/plugin.c -o %t/plugin.so
// RUN: timeout 600 talos -O3 --execution-tier=native --vpi=full --mlir-timing %t/design.sv %t/plugin.so -o %t/sim 2> %t/plan
// RUN: FileCheck %s --check-prefix=KERNEL < %t/plan
// RUN: timeout 300 %t/sim | FileCheck %s

// The wire ports collapse onto one resolved net (IEEE 1800-2023 23.3.3.7,
// lrm-2023.txt:49285). The held puts at 2, 9 and 11 publish rising edges;
// a driver change at 5 is masked by force, and release publishes the
// driver's high value at 6 (38.34, lrm-2023.txt:73564-73570, 73592-73595).
// The cbReadWriteSynch put at 8 makes a.good low in Preponed at 9. The put
// back to high at 9 arrives after sampling, so only a fails on that tick
// (4.10 Table 4-1, lrm-2023.txt:4028-4031; 16.5.1, lines 25521-25525).
// KERNEL: talos observed kernel: __talos_observed_{{[0-9_]+}} members=2
// CHECK: a pass=3 fail=1 b pass=4 fail=0

//--- design.sv
module monitor(input wire clk, input bit good, output int passes, fails);
  timeunit 1ns; timeprecision 1ns;
  checked: assert property (@(posedge clk) good) passes++; else fails++;
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit drive;
  bit good = 1;
  wire clk;
  assign clk = drive;
  int a_pass, a_fail, b_pass, b_fail;
  monitor a(clk, good, a_pass, a_fail);
  monitor b(clk, 1'b1, b_pass, b_fail);
  initial begin
    #12;
    $display("a pass=%0d fail=%0d b pass=%0d fail=%0d",
             a_pass, a_fail, b_pass, b_fail);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stddef.h>

struct write {
  PLI_UINT32 time;
  PLI_INT32 reason;
  const char *name;
  PLI_INT32 value;
  PLI_INT32 flag;
};

static const struct write writes[] = {
    {2, cbAfterDelay, "top.a.clk", 1, vpiNoDelay},
    {3, cbAfterDelay, "top.clk", 0, vpiNoDelay},
    {4, cbAfterDelay, "top.b.clk", 0, vpiForceFlag},
    {5, cbAfterDelay, "top.drive", 1, vpiNoDelay},
    {6, cbAfterDelay, "top.a.clk", 1, vpiReleaseFlag},
    {7, cbAfterDelay, "top.clk", 0, vpiNoDelay},
    {8, cbReadWriteSynch, "top.good", 0, vpiNoDelay},
    {9, cbAfterDelay, "top.b.clk", 1, vpiNoDelay},
    {9, cbReadWriteSynch, "top.good", 1, vpiNoDelay},
    {10, cbAfterDelay, "top.clk", 0, vpiNoDelay},
    {11, cbAfterDelay, "top.a.clk", 1, vpiNoDelay},
};

static PLI_INT32 put(p_cb_data callback) {
  const struct write *write = (const struct write *)callback->user_data;
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)write->name, NULL);
  assert(object);
  s_vpi_value value = {.format = vpiIntVal};
  value.value.integer = write->value;
  vpi_put_value(object, &value, NULL, write->flag);
  assert(!vpi_chk_error(NULL));
  if (write->flag == vpiReleaseFlag)
    assert(value.value.integer == write->value);
  return 0;
}

static void startup(void) {
  for (unsigned i = 0; i < sizeof(writes) / sizeof(writes[0]); ++i) {
    s_vpi_time time = {.type = vpiSimTime, .low = writes[i].time};
    s_cb_data callback = {.reason = writes[i].reason, .cb_rtn = put,
                          .time = &time, .user_data = (PLI_BYTE8 *)&writes[i]};
    assert(vpi_register_cb(&callback));
  }
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
