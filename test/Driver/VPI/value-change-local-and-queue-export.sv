// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=read %t/design.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/design.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=read %t/design.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/design.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=read %t/design.sv %t/watch.so -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=read %t/design.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// IEEE 1800-2023 35.8, 38.36.1: cbValueChange registration works beside
// exported DPI functions that read a queue element, use local fixed or queue
// arrays, or update their own private static locals.
// CHECK: c 5 1
// CHECK-NEXT: c 15 2
// CHECK-NEXT: r1 6 7 21 6
// CHECK-NEXT: c 25 3
// CHECK-NEXT: r2 7 13 32 8

//--- design.sv
module top;
  bit clk;
  int q;
  int aq[$] = '{4};
  always #5 clk = !clk;
  always @(posedge clk) q <= q + 1;

  import "DPI-C" context function int fetch_q();
  import "DPI-C" context function int fetch_arr();
  import "DPI-C" context function int fetch_static();
  import "DPI-C" context function int fetch_lq();
  export "DPI-C" function ex_q;
  export "DPI-C" function ex_arr;
  export "DPI-C" function ex_static;
  export "DPI-C" function ex_lq;

  function int ex_q();
    return q + aq[0];
  endfunction

  function int ex_arr();
    int a[4];
    a[0] = q;
    a[1] = a[1] + 5;
    return a[0] + a[1];
  endfunction

  function int ex_static();
    static int s;
    s++;
    return q * 10 + s;
  endfunction

  function automatic int ex_lq();
    int lq[$];
    for (int i = 0; i < 3; i++)
      lq.push_back(q + i);
    return lq[0] + lq[2];
  endfunction

  initial begin
    #17 $display("r1 %0d %0d %0d %0d",
                 fetch_q(), fetch_arr(), fetch_static(), fetch_lq());
    #10 $display("r2 %0d %0d %0d %0d",
                 fetch_q(), fetch_arr(), fetch_static(), fetch_lq());
    $finish(0);
  end
endmodule

//--- watch.c
#include "vpi_user.h"
extern int ex_q(void);
extern int ex_arr(void);
extern int ex_static(void);
extern int ex_lq(void);
int fetch_q(void) { return ex_q(); }
int fetch_arr(void) { return ex_arr(); }
int fetch_static(void) { return ex_static(); }
int fetch_lq(void) { return ex_lq(); }
static PLI_INT32 change(p_cb_data d) {
  vpi_printf("c %u %d\n", d->time->low, d->value->value.integer);
  return 0;
}
static PLI_INT32 start(p_cb_data d) {
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data w = {.reason = cbValueChange, .cb_rtn = change,
                 .time = &t, .value = &v,
                 .obj = vpi_handle_by_name("top.q", 0)};
  if (!w.obj)
    vpi_printf("noobj\n");
  else if (!vpi_register_cb(&w))
    vpi_printf("regfail\n");
  return 0;
}
static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
