// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/watch_cp.c -I%resource_dir/include -o %t/watch_cp.so
// RUN: %target_clang -fPIC -shared -nostdlib %t/watch_q.c -I%resource_dir/include -o %t/watch_q.so
// RUN: talos --std=1800-2023 -O3 --vpi=read %t/top.sv %t/watch_cp.so -o %t/sim_cp
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim_cp 2> %t/diag_cp | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag_cp
// RUN: talos --std=1800-2023 -O3 --vpi=read %t/top.sv %t/watch_q.so -o %t/sim_q && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim_q 2> %t/diag_q | FileCheck %s && FileCheck %s --check-prefix=DIAG < %t/diag_q

// IEEE 1800-2023 38.36.1: a read-only cbValueChange callback on a clocked
// blocking toggle or NBA output drains the actor's ordinary NBA in the
// postponed slot hook without leaving and re-preparing the exclusive periodic
// clock loop on every cycle.

// CHECK: 100
// CHECK-NEXT: hits 100
// DIAG: talos-signal-diagnostics {{.*}}aot_fallbacks=0 {{.*}}periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}

//--- watch_cp.c
#include <vpi_user.h>

static unsigned hits;

static PLI_INT32 finish(p_cb_data d) {
  (void)d;
  vpi_printf("hits %u\n", hits);
  return 0;
}

static PLI_INT32 tick(p_cb_data d) {
  ++hits;
  if (d->time->high || d->time->low != 8 * hits - 4 ||
      d->value->value.integer != (int)(hits & 1))
    vpi_printf("mismatch %u\n", hits);
  return 0;
}

static PLI_INT32 start(p_cb_data d) {
  (void)d;
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange,
                  .cb_rtn = tick,
                  .obj = vpi_handle_by_name((PLI_BYTE8 *)"top.cp", 0),
                  .time = &t,
                  .value = &v};
  if (!cb.obj || !vpi_register_cb(&cb))
    vpi_printf("failed\n");
  return 0;
}

static void init(void) {
  s_cb_data a = {.reason = cbStartOfSimulation, .cb_rtn = start};
  s_cb_data b = {.reason = cbEndOfSimulation, .cb_rtn = finish};
  vpi_register_cb(&a);
  vpi_register_cb(&b);
}

void (*vlog_startup_routines[])(void) = {init, 0};

//--- watch_q.c
#include <vpi_user.h>

static unsigned hits;

static PLI_INT32 finish(p_cb_data d) {
  (void)d;
  vpi_printf("hits %u\n", hits);
  return 0;
}

static PLI_INT32 tick(p_cb_data d) {
  ++hits;
  if (d->time->high || d->time->low != 8 * hits - 4 ||
      d->value->value.integer != (int)hits)
    vpi_printf("mismatch %u\n", hits);
  return 0;
}

static PLI_INT32 start(p_cb_data d) {
  (void)d;
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange,
                  .cb_rtn = tick,
                  .obj = vpi_handle_by_name((PLI_BYTE8 *)"top.q", 0),
                  .time = &t,
                  .value = &v};
  if (!cb.obj || !vpi_register_cb(&cb))
    vpi_printf("failed\n");
  return 0;
}

static void init(void) {
  s_cb_data a = {.reason = cbStartOfSimulation, .cb_rtn = start};
  s_cb_data b = {.reason = cbEndOfSimulation, .cb_rtn = finish};
  vpi_register_cb(&a);
  vpi_register_cb(&b);
}

void (*vlog_startup_routines[])(void) = {init, 0};

//--- top.sv
module top;
  bit clk, cp;
  int q;
  always #4 clk = ~clk;
  always @(posedge clk) cp = ~cp;
  always @(posedge clk) q <= q + 1;
  initial begin
    #801 $display("%0d", q + cp);
    $finish(0);
  end
endmodule
