// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines

// IEEE 1800-2023 38.34 (LRM text lines 73564–73573, 73592–73595):
// Force changes q immediately. Release returns its driver value (10.6.2,
// lines 16495–16497). A no-delay put replaces that value until the driver
// changes. The callback runs when b publishes dirty during a's Active
// handoff. Rechecking q after the handoff makes a see the last put.
// The callback needs bytecode publication for this cohort's writer.
// CHECK: t=5 evict=1 force=9 release=3 released_q=3 put=5
// CHECK-NEXT: t=5 q=5 d_a=6 evict=1 dirty=1
// CHECK-NEXT: t=10 q=7 d_a=8 evict=1 dirty=1

//--- design.sv
module top;
  logic [3:0] driver = 3;
  wire [3:0] q = driver;
  logic [3:0] d_a;
  logic evict, dirty, x = 0, y = 0;

  always_comb begin : a
    d_a = q;
    evict = 0;
    if (x) evict = 1;
    if (dirty) d_a = d_a + 4'd1;
  end

  always_comb begin : b
    dirty = 0;
    if (evict || y) dirty = 1;
  end

  initial begin
    #5;
    x = 1;
    y = 1;
    #0;
    $display("t=%0t q=%0d d_a=%0d evict=%b dirty=%b", $time, q, d_a, evict, dirty);
    #5;
    driver = 7;
    #0;
    $display("t=%0t q=%0d d_a=%0d evict=%b dirty=%b", $time, q, d_a, evict, dirty);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle q, evict;
static int done;

static int read_int(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static PLI_INT32 dirty_changed(p_cb_data data) {
  if (done || data->value->value.integer != 1)
    return 0;
  done = 1;

  int a_ran = read_int(evict);
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 9;
  vpi_put_value(q, &value, 0, vpiForceFlag);
  int forced = read_int(q);
  vpi_put_value(q, &value, 0, vpiReleaseFlag);
  int released = value.value.integer;
  int released_q = read_int(q);
  value.value.integer = 5;
  vpi_put_value(q, &value, 0, vpiNoDelay);
  vpi_printf("t=%u evict=%d force=%d release=%d released_q=%d put=%d\n",
             data->time->low, a_ran, forced, released, released_q, read_int(q));
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  q = vpi_handle_by_name((PLI_BYTE8 *)"top.q", 0);
  evict = vpi_handle_by_name((PLI_BYTE8 *)"top.evict", 0);
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value format = {vpiIntVal};
  s_cb_data callback = {cbValueChange, dirty_changed, 0, &time, &format, 0, 0};
  callback.obj = vpi_handle_by_name((PLI_BYTE8 *)"top.dirty", 0);
  if (!q || vpi_get(vpiType, q) != vpiNet || !evict || !callback.obj ||
      !vpi_register_cb(&callback))
    vpi_printf("net handoff callback setup failed\n");
  return 0;
}

static void boot(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {boot, 0};
