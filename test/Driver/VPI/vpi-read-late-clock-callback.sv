// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/late.c -I%resource_dir/include -o %t/late.so
// RUN: talos --std=1800-2023 -O3 --vpi=read %t/top.sv %t/late.so -o %t/sim_read
// RUN: %t/sim_read | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %t/top.sv %t/late.so -o %t/sim_full
// RUN: %t/sim_full | FileCheck %s

// IEEE 1800-2023 38.36.1, 38.36.2: a value-change callback on a periodic clock
// registered from another callback must observe every subsequent clock edge
// immediately rather than waiting for the clock loop's next runtime deadline.

// CHECK: 10 0
// CHECK-NEXT: 15 1
// CHECK-NEXT: 20 0
// CHECK-NEXT: D27
// CHECK-NEXT: N30
// CHECK-NEXT: 40 0
// CHECK-NEXT: 45 1
// CHECK-NOT: {{.}}

//--- late.c
#include <vpi_user.h>

static vpiHandle clk_cb = 0;

static PLI_INT32 on_next(p_cb_data d) {
  vpi_printf("N%u\n", d->time->low);
  return 0;
}

static PLI_INT32 on_delay(p_cb_data d) {
  vpi_printf("D%u\n", d->time->low);
  s_vpi_time tn = {.type = vpiSimTime, .high = 0, .low = 0};
  s_cb_data cn = {.reason = cbNextSimTime, .cb_rtn = on_next, .time = &tn};
  if (!vpi_register_cb(&cn))
    vpi_printf("next_failed\n");
  return 0;
}

static PLI_INT32 on_edge(p_cb_data d) {
  vpi_printf("%u %d\n", d->time->low, d->value->value.integer);
  if (d->time->low == 20 && clk_cb) {
    vpi_remove_cb(clk_cb);
    clk_cb = 0;
  }
  return 0;
}

static vpiHandle observe(const char *name, PLI_INT32 (*fn)(p_cb_data)) {
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data w = {.reason = cbValueChange,
                 .cb_rtn = fn,
                 .time = &t,
                 .value = &v,
                 .obj = vpi_handle_by_name((PLI_BYTE8 *)name, 0)};
  if (!w.obj) {
    vpi_printf("vpi_obj_failed %s\n", name);
    return 0;
  }
  vpiHandle h = vpi_register_cb(&w);
  if (!h)
    vpi_printf("vpi_cb_failed %s\n", name);
  return h;
}

static PLI_INT32 on_cp(p_cb_data d) {
  if (d->time->low == 5) {
    clk_cb = observe("top.c", on_edge);
  } else if (d->time->low == 25) {
    s_vpi_time td = {.type = vpiSimTime, .high = 0, .low = 2};
    s_cb_data cd = {.reason = cbAfterDelay, .cb_rtn = on_delay, .time = &td};
    if (!vpi_register_cb(&cd))
      vpi_printf("delay_failed\n");
  } else if (d->time->low == 35 && !clk_cb) {
    clk_cb = observe("top.c", on_edge);
  }
  return 0;
}

static PLI_INT32 start(p_cb_data d) {
  (void)d;
  observe("top.cp", on_cp);
  return 0;
}

static void setup(void) {
  s_cb_data s = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&s);
}

void (*vlog_startup_routines[])(void) = {setup, 0};

//--- top.sv
module top;
  bit c, cp;
  always #5 c = ~c;
  always @(posedge c) cp = ~cp;
  initial begin #47; @(posedge c); #0; end
  initial #49 $finish(0);
endmodule
