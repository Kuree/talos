// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -O2 -nostdlib -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O3 --vpi=read --mlir-timing %t/top.sv %t/watch.so -o %t/native 2> %t.plan
// RUN: FileCheck %s --check-prefix=KERNEL < %t.plan
// RUN: %t/native | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.5.1 (lines 25485-25491) samples data before the NBA
// at time 5. The disable condition uses its current value at time 15
// (16.12, lines 28807-28829). Pass/fail actions run in Reactive
// (4.4.2.5-4.4.2.6, lines 3553-3565). The value change callbacks report
// the published values (38.36.1, lines 74040-74048).

// KERNEL: talos observed kernel: __talos_observed_{{[0-9_]+}} members=2
// CHECK: vpiAssert top.a.check_data
// CHECK-NEXT: vpiAssert top.b.check_data
// CHECK-NEXT: top.data=1 at 2
// CHECK-NEXT: top.clk=1 at 5
// CHECK-NEXT: top.data=0 at 5
// CHECK-DAG: top.a.check_data pass 5
// CHECK-DAG: top.b.check_data pass 5
// CHECK-NEXT: top.clk=0 at 10
// CHECK-NEXT: top.disabled=1 at 15
// CHECK-NEXT: top.clk=1 at 15
// CHECK-NEXT: top.disabled=0 at 17
// CHECK-NEXT: top.clk=0 at 20
// CHECK-NEXT: top.clk=1 at 25
// CHECK-DAG: top.a.check_data fail 25
// CHECK-DAG: top.b.check_data fail 25

//--- top.sv
module monitor;
  timeunit 1ns;
  timeprecision 1ns;

  check_data: assert property (@(posedge top.clk) disable iff (top.disabled)
                               top.data)
    $display("%m pass %0d", $time);
  else
    $display("%m fail %0d", $time);
endmodule

module top;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk, data, disabled;
  monitor a(), b();
  initial begin
    #2 data = 1;
    #3 clk = 1;
    data <= 0;
    #5 clk = 0;
    #5 disabled = 1;
    clk = 1;
    #2 disabled = 0;
    #3 clk = 0;
    #5 clk = 1;
    #1 $finish;
  end
endmodule

//--- watch.c
#include "sv_vpi_user.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>

static PLI_INT32 changed(p_cb_data cb) {
  assert(cb->time->type == vpiSimTime && cb->time->high == 0);
  assert(cb->value->format == vpiIntVal);
  printf("%s=%d at %" PRIu32 "\n", (const char *)cb->user_data,
         cb->value->value.integer, cb->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  const char *assertions[] = {"top.a.check_data", "top.b.check_data"};
  for (unsigned i = 0; i < sizeof(assertions) / sizeof(*assertions); ++i) {
    vpiHandle assertion = vpi_handle_by_name((PLI_BYTE8 *)assertions[i], NULL);
    assert(assertion && vpi_get(vpiType, assertion) == vpiAssert);
    printf("vpiAssert %s\n", vpi_get_str(vpiFullName, assertion));
  }
  const char *signals[] = {"top.clk", "top.data", "top.disabled"};
  for (unsigned i = 0; i < sizeof(signals) / sizeof(*signals); ++i) {
    vpiHandle signal = vpi_handle_by_name((PLI_BYTE8 *)signals[i], NULL);
    assert(signal);
    s_vpi_time time = {.type = vpiSimTime};
    s_vpi_value value = {.format = vpiIntVal};
    s_cb_data watch = {.reason = cbValueChange, .cb_rtn = changed,
                       .obj = signal, .time = &time, .value = &value,
                       .user_data = (PLI_BYTE8 *)signals[i]};
    assert(vpi_register_cb(&watch));
  }
  return 0;
}

static void startup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  assert(vpi_register_cb(&cb));
}
void (*vlog_startup_routines[])(void) = {startup, NULL};
