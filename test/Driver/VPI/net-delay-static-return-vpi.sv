// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=full %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=full %t/top.sv %t/watch.so -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// VPI value-change callbacks and reads observe the real static return variable
// written when a net delay function runs (IEEE 1800-2023 13.4.1, 13.4.2,
// 28.16, 38.36.1).
// CHECK: accepted result
// CHECK-NEXT: cb top.latency.latency 0 2
// CHECK-NEXT: read top.latency.latency 2
// CHECK-NEXT: y4=0
// CHECK-NEXT: cb top.latency.latency 5 3
// CHECK-NEXT: y7=0
// CHECK-NEXT: y9=1
// CHECK-NEXT: read top.latency.latency 3

//--- top.sv
`timescale 1ns/1ns
module top;
  int n = 2;
  bit src;
  function int latency(input int x);
    if (x > 0) return x;
    return latency;
  endfunction
  wire #(latency(n)) y;
  assign y = src;
  initial begin
    #4 $display("y4=%b", y);
    n = 3;
    #1 src = 1;
    #2 $display("y7=%b", y);
    #2 $display("y9=%b", y);
    #2;
  end
endmodule

//--- watch.c
#include <vpi_user.h>

static PLI_INT32 change(p_cb_data d) {
  vpi_printf("cb %s %u %d\n", (char *)d->user_data, d->time->low,
             d->value->value.integer);
  return 0;
}

static PLI_INT32 readnow(p_cb_data d) {
  s_vpi_value v = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name("top.latency.latency", 0), &v);
  vpi_printf("read top.latency.latency %d\n", v.value.integer);
  return 0;
}

static PLI_INT32 start(p_cb_data d) {
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = change, .time = &t,
                  .value = &v, .user_data = "top.latency.latency",
                  .obj = vpi_handle_by_name("top.latency.latency", 0)};
  if (vpi_register_cb(&cb))
    vpi_printf("accepted result\n");
  for (int i = 3; i <= 10; i += 7) {
    s_vpi_time rt = {.type = vpiSimTime, .low = i};
    s_cb_data rcb = {.reason = cbReadOnlySynch, .cb_rtn = readnow, .time = &rt};
    vpi_register_cb(&rcb);
  }
  return 0;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
