// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 STOP=102 %t/sim 2> %t/short.diag | FileCheck %s --check-prefix=SHORT
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 STOP=302 %t/sim 2> %t/long.diag | FileCheck %s --check-prefix=LONG
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 EVERY=1 STOP=198 %t/sim 2> %t/toggle1.diag | FileCheck %s --check-prefix=TOGGLE1
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 EVERY=1 STOP=298 %t/sim 2> %t/toggle2.diag | FileCheck %s --check-prefix=TOGGLE2
// RUN: cat %t/short.diag %t/long.diag %t/toggle1.diag %t/toggle2.diag | FileCheck %s --check-prefix=DIAG

// While a VPI client observes the running design (here a cbNBASynch,
// IEEE 1800-2023 38.36.2), every suspended process also waits through a
// runtime subscription. Once the client is gone, the next time slot drops
// those that the generated code's static fanout wakes again. A zero-delay
// put from a cbAfterDelay observes nothing (38.34): it lands at its slot's
// Pre-NBA point, which the runtime reaches without a lease
// (vpi-put-pre-active-clock.sv). The always @(inc) process, woken by the
// put at 33 after the subscriptions are gone, still runs: w follows the put.
// SHORT: nba t=15 q=1 r=1
// SHORT-NEXT: final q=17 inc=2 r=17 s=18 w=6 acc=5.0
// LONG: nba t=15 q=1 r=1
// LONG-NEXT: final q=57 inc=2 r=57 s=58 w=6 acc=15.0

// The same put lands every 10 ns, observed by a cbNBASynch 3 ns later.
// TOGGLE1: final q=30 inc=2 r=28 s=29 w=6 acc=10.0
// TOGGLE2: final q=45 inc=2 r=43 s=44 w=6 acc=15.0

// After the last release, the 200 ns from 102 to 302 examine 40 subscribers,
// as a run with no callbacks does; kept subscriptions would add their own.
// Taken and released every 10 ns, each lease adds the waits it restores to
// the one clock edge it covers, so the count grows by the same 40 per
// 100 ns without accumulating subscriptions.
// DIAG: subscribers_examined=[[#EXAMINED:]] readiness_calls=
// DIAG: subscribers_examined=[[#EXAMINED+40]] readiness_calls=
// DIAG: subscriptions_high_water=4 subscribers_examined=[[#TOGGLED:]] readiness_calls=
// DIAG: subscriptions_high_water=4 subscribers_examined=[[#TOGGLED+40]] readiness_calls=

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, inc = 1, r = 0, s, w;
  real acc = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + inc;
  always_ff @(negedge clk) r <= q;
  always @(posedge clk) acc <= acc + 0.5;
  always_comb s = r + 8'd1;
  always @(inc) w = inc * 8'd3;
  final $display("final q=%0d inc=%0d r=%0d s=%0d w=%0d acc=%0.1f", q, inc,
                 r, s, w, acc);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static void put_inc(int number) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.inc", 0), &value, &now,
                vpiInertialDelay);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 nba_once(p_cb_data data) {
  printf("nba t=%u q=%d r=%d\n", data->time->low, get("top.q"), get("top.r"));
  return 0;
}

static PLI_INT32 put_once(p_cb_data unused) {
  (void)unused;
  put_inc(2);
  return 0;
}

static PLI_INT32 nba_every(p_cb_data unused) {
  (void)unused;
  return 0;
}

static PLI_INT32 put_every(p_cb_data data) {
  put_inc(data->time->low / 10 % 2 + 1);
  at(cbNBASynch, 3, nba_every);
  at(cbAfterDelay, 10, put_every);
  return 0;
}

static PLI_INT32 stop(p_cb_data unused) {
  (void)unused;
  vpi_control(vpiFinish, 0);
  return 0;
}

static void startup(void) {
  at(cbAfterDelay, atoi(getenv("STOP")), stop);
  if (getenv("EVERY")) {
    at(cbAfterDelay, 2, put_every);
    return;
  }
  at(cbNBASynch, 15, nba_once);
  at(cbAfterDelay, 33, put_once);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
