// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=ROUTE < %t.diag

// A context import may use VPI (IEEE 1800-2023 35.5.1.3,
// lrm-2023.txt:64138-64140). A watch registered by that import receives
// changes the caller makes after returning (38.36.1, lines 74042-74048).
// CHECK: value registered
// CHECK-NEXT: value=2 time=15
// CHECK-NEXT: value=3 time=15
// CHECK-NEXT: value=4 time=25
// CHECK-NEXT: control registered
// CHECK-NEXT: control=7 time=28
// CHECK-NOT: {{.}}
// ROUTE: aot_checkpoints={{[1-9][0-9]*}} {{.*}}eval_dispatches={{[1-9][0-9]*}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int value = 0, control = 0;
  import "DPI-C" context function void watch(int active_writer);
`ifdef NESTED
  function automatic void install_watch(int active_writer);
    watch(active_writer);
  endfunction
  function automatic void enter(int active_writer);
    install_watch(active_writer);
  endfunction
  `define TEST_WATCH enter
`else
  `define TEST_WATCH watch
`endif
  always #5 clk = ~clk;
  always @(posedge clk) begin
    if (value == 1) begin
      `TEST_WATCH(1);
      value = 2;
      value = 3;
    end else begin
      value = value + 1;
    end
  end
  initial begin
    #27 `TEST_WATCH(0);
    #1 control = 7;
    #1 $finish;
  end
endmodule
`undef TEST_WATCH

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data cb) {
  vpi_printf("%s=%d time=%u\n", vpi_get_str(vpiName, cb->obj),
             cb->value->value.integer, cb->time->low);
  return 0;
}

void watch(int active_writer) {
  const char *name = active_writer ? "value" : "control";
  s_vpi_time time = {vpiSimTime};
  s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, changed,
                  vpi_handle_by_name(active_writer ? "top.value" : "top.control", 0), &time, &value};
  vpi_printf("%s %s\n", name,
             vpi_register_cb(&cb) ? "registered" : "registration refused");
}

void (*vlog_startup_routines[])(void) = {0};
