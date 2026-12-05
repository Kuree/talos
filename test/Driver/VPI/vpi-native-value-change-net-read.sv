// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos -O3 --two-state --vpi=read --execution-tier=native %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim > %t/output
// RUN: FileCheck %s < %t/output

// CHECK-NOT: {{.}}
// CHECK: 2 vector=0001
// CHECK-NEXT: 4 vector=0011
// CHECK-NEXT: 4 part=01
// CHECK-NEXT: 6 vector=1101
// CHECK-NEXT: 6 bit=1
// CHECK-NEXT: 6 part=10
// CHECK-NEXT: 8 vector=1100
// CHECK-NEXT: 10 vector=0000
// CHECK-NEXT: 10 bit=0
// CHECK-NEXT: 10 part=00
// CHECK-NOT: {{.}}

//--- design.sv
`timescale 1ns/1ns
module sink(input wire [3:0] port);
endmodule

module top;
  bit [3:0] source = 0;
  wire [3:0] observed = source;
  sink child(observed);
  clocking view @(posedge source[0]);
    input part = observed[2:1];
  endclocking

  initial begin
    #2 source = 1;
    #2 source = 3;
    #2 source = 13;
    #2 source = 12;
    #2 source = 0;
    #2 $finish;
  end
endmodule

//--- plugin.c
#include <stdlib.h>
#include <string.h>
#include <sv_vpi_user.h>

static void fail(const char *operation) {
  s_vpi_error_info error = {0};
  vpi_chk_error(&error);
  vpi_printf("%s: %s\n", operation, error.message ? error.message : "failed");
  exit(1);
}

static PLI_INT32 changed(p_cb_data cb) {
  s_vpi_value value = {.format = vpiBinStrVal};
  vpi_get_value(cb->obj, &value);
  if (vpi_chk_error(0) || strcmp(cb->value->value.str, value.value.str))
    fail("callback readback");
  vpi_printf("%u %s=%s\n", cb->time->low, cb->user_data, cb->value->value.str);
  return 0;
}

static void watch(vpiHandle object, PLI_INT32 type, char *name) {
  if (!object || vpi_get(vpiType, object) != type)
    fail(name);
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiBinStrVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = changed, .obj = object,
                  .time = &time, .value = &value, .user_data = name};
  if (!vpi_register_cb(&cb))
    fail(name);
}

static PLI_INT32 start_watches(p_cb_data cb) {
  vpiHandle port = vpi_handle_by_name("top.child.port", 0);
  vpiHandle observed = vpi_handle_by_name("top.observed", 0);
  vpiHandle view = vpi_handle_by_name("top.view", 0);
  vpiHandle inputs = view ? vpi_iterate(vpiClockingIODecl, view) : 0;
  vpiHandle part = inputs ? vpi_handle(vpiExpr, vpi_scan(inputs)) : 0;
  watch(port, vpiNet, "vector");
  watch(vpi_handle_by_index(observed, 2), vpiNetBit, "bit");
  s_vpi_value closest = {.format = vpiObjTypeVal};
  vpi_get_value(part, &closest);
  if (vpi_chk_error(0) || closest.format != vpiVectorVal)
    fail("part-select value format");
  watch(part, vpiPartSelect, "part");
  return 0;
}

static PLI_INT32 start(p_cb_data ignored) {
  s_vpi_time time = {.type = vpiSimTime, .low = 1};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = start_watches, .time = &time};
  if (!vpi_register_cb(&cb))
    fail("after delay");
  return 0;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  if (!vpi_register_cb(&cb))
    fail("setup");
}

void (*vlog_startup_routines[])(void) = {setup, 0};
