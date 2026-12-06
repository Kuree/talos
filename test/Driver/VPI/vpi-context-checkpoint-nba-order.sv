// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines

// The context call registers the watch and requests a zero-delay inertial
// VPI put. It lands at the Pre-NBA cut before HDL NBAs (IEEE 1800-2023
// 4.4.3.3, lrm-2023.txt:3627-3630). In 38.34, “scheduled events on the
// object” means events scheduled by vpi_put_value (vpiSchedEvent), so
// the put does not cancel the caller's HDL NBAs (lrm-2023.txt:73557-73559,
// 73574-73587). The two NBAs then land in execution order (10.4.2,
// lrm-2023.txt:16255-16258).
// CHECK: ordered=2 time=15
// CHECK-NEXT: ordered=1 time=15
// CHECK-NEXT: ordered=3 time=15
// CHECK-NEXT: final ordered=3
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int count = 0, ordered = 0;
  import "DPI-C" context function void watch_and_put();
  always #5 clk = ~clk;
  always @(posedge clk) begin
    count <= count + 1;
    if (count == 1) begin
      ordered <= 1;
      watch_and_put();
      ordered <= 3;
    end
  end
  initial begin
    #26;
    $display("final ordered=%0d", ordered);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data cb) {
  vpi_printf("ordered=%d time=%u\n", cb->value->value.integer, cb->time->low);
  return 0;
}

void watch_and_put(void) {
  vpiHandle target = vpi_handle_by_name("top.ordered", 0);
  s_vpi_time now = {vpiSimTime};
  s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, changed, target, &now, &value};
  if (!vpi_register_cb(&cb))
    vpi_printf("registration refused\n");
  value.value.integer = 2;
  vpi_put_value(target, &value, &now, vpiInertialDelay);
}

void (*vlog_startup_routines[])(void) = {0};
