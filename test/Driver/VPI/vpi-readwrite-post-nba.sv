// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 Table 4-1 places cbReadWriteSynch in "Pre-NBA or Post-NBA"
// and 38.36.2 says its time "may be before or after nonblocking assignment
// events have been processed". Talos runs it in Post-NBA (4.4.3.4: "after the
// events in the NBA region are evaluated"), once the NBA updates and the
// Active work they wake are done (4.5), and before the reactive region set.
// cbNBASynch stays in Pre-NBA.
// At t=5 cbNBASynch reads the old q, and cbReadWriteSynch reads the new q and
// the always_comb result c that follows it, before the program's Reactive
// code (24.3.1) runs.
// At t=15 a vpiNoDelay put (38.34) from cbReadWriteSynch comes after the
// design's q <= d, so the put stays.
// At t=25 a zero-delay vpiInertialDelay put lands like a nonblocking
// assignment on the slot's next pass through the NBA region, after the design
// update that the earlier pass committed, so it stays too.
// At t=35 a cbReadWriteSynch that registers another for the same time runs it
// on a later pass, though no design event is left in the slot.
// At t=45 cbReadWriteSynch runs before cbAtEndOfSimTime (Pre-Postponed), and a
// cbReadWriteSynch registered from cbAtEndOfSimTime runs on the slot's next
// pass, still before cbReadOnlySynch.
// At t=55 the program's Reactive code registers a cbReadWriteSynch through an
// imported function, then waits #0 in Re-Inactive. The callback waits for the
// reactive set to finish: "once the Reactive, Re-Inactive, Pre-Re-NBA,
// Re-NBA, or Post-Re-NBA regions are processed, iteration over the other
// regions does not resume until these five regions are empty" (4.5).
// CHECK: nba t=5 q=0 c=1
// CHECK-NEXT: rw t=5 pass=1 q=1 c=2
// CHECK-NEXT: reactive t=5 q=1
// CHECK-NEXT: nba t=15 q=1 c=2
// CHECK-NEXT: rw t=15 pass=1 q=2 c=3
// CHECK-NEXT: readonly t=15 q=55 c=56
// CHECK-NEXT: nba t=25 q=55 c=56
// CHECK-NEXT: rw t=25 pass=1 q=3 c=4
// CHECK-NEXT: readonly t=25 q=66 c=67
// CHECK-NEXT: nba t=35 q=66 c=67
// CHECK-NEXT: rw t=35 pass=1 q=4 c=5
// CHECK-NEXT: rw t=35 pass=2 q=4 c=5
// CHECK-NEXT: readonly t=35 q=4 c=5
// CHECK-NEXT: rw45 t=45 pass=1 q=5
// CHECK-NEXT: endtime t=45
// CHECK-NEXT: rw45 t=45 pass=2 q=5
// CHECK-NEXT: readonly t=45 q=5 c=6
// CHECK-NEXT: re-inactive t=55
// CHECK-NEXT: rw55 t=55 q=6
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  logic clk = 0;
  logic [7:0] d = 1, q = 0, c;
  always #5 clk = ~clk;
  always_ff @(posedge clk) begin
    q <= d;
    d <= d + 8'd1;
  end
  always_comb c = q + 8'd1;
  probe probe(clk);
  initial #60 $finish;
endmodule

// The program keeps waiting: when every program's initial procedures end,
// simulation ends (24.3).
program probe(input logic clk);
  import "DPI-C" function void arm_read_write();
  initial forever @(posedge clk)
    if ($time == 5) $display("reactive t=%0t q=%0d", $time, top.q);
  initial begin
    #55 arm_read_write();
    #0 $display("re-inactive t=%0t", $time);
  end
endprogram

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static void put(int value, PLI_INT32 flags) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.q", 0), &bits, &now, flags);
  assert(!vpi_chk_error(0));
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("readonly t=%u q=%d c=%d\n", data->time->low, get("top.q"),
         get("top.c"));
  return 0;
}

static PLI_INT32 nba_synch(p_cb_data data) {
  printf("nba t=%u q=%d c=%d\n", data->time->low, get("top.q"), get("top.c"));
  return 0;
}

static int pass;

static PLI_INT32 read_write(p_cb_data data) {
  unsigned t = data->time->low;
  printf("rw t=%u pass=%d q=%d c=%d\n", t, ++pass, get("top.q"),
         get("top.c"));
  if (t == 15)
    put(55, vpiNoDelay);
  if (t == 25)
    put(66, vpiInertialDelay);
  if (t == 35 && pass == 1) {
    at(cbReadWriteSynch, 0, read_write);
    return 0;
  }
  if (t != 5)
    at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static int pass45;

static PLI_INT32 read_write45(p_cb_data data) {
  printf("rw45 t=%u pass=%d q=%d\n", data->time->low, ++pass45, get("top.q"));
  return 0;
}

static PLI_INT32 end_time(p_cb_data data) {
  printf("endtime t=%u\n", data->time->low);
  at(cbReadWriteSynch, 0, read_write45);
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 edge45(p_cb_data data) {
  (void)data;
  at(cbReadWriteSynch, 0, read_write45);
  at(cbAtEndOfSimTime, 0, end_time);
  return 0;
}

static PLI_INT32 read_write55(p_cb_data data) {
  printf("rw55 t=%u q=%d\n", data->time->low, get("top.q"));
  return 0;
}

void arm_read_write(void) { at(cbReadWriteSynch, 0, read_write55); }

static PLI_INT32 edge(p_cb_data data) {
  (void)data;
  pass = 0;
  at(cbNBASynch, 0, nba_synch);
  at(cbReadWriteSynch, 0, read_write);
  return 0;
}

static void startup(void) {
  for (PLI_UINT32 t = 5; t <= 35; t += 10)
    at(cbAfterDelay, t, edge);
  at(cbAfterDelay, 45, edge45);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
