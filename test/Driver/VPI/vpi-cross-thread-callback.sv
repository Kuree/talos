// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -DNO_VALUE_CHANGE -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// Compatibility extension (docs/vpi.md): IEEE 1800-2023 says nothing about
// threads. cocotb's bridge runs Python on a second thread while the
// simulation thread waits inside a VPI callback, and that thread calls VPI.
// A thread with no simulation of its own acts for the one simulation inside a
// VPI callback. A worker reads the time and q and writes q now: at t=0 from
// cbStartOfSimulation, where the simulation thread holds the context's
// transaction lock only, and at t=7 from cbAfterDelay, where it holds both of
// its locks. At t=7 the worker also writes q with a zero inertial delay
// (38.34) and uses a handle it released, an error that delivers cbPLIError
// (38.36.3) on the worker; a second thread started there finds no simulation
// while the worker acts for it, and the worker then reads the error. The
// simulation thread carries on with VPI and the scheduler. The delayed write
// lands in the time slot's NBA region. At t=3 the simulation thread waits in
// an imported function, not a VPI callback, so a worker finds no simulation.
// The CHANGE lines, checked on the bytecode tier
// (vpi-cross-thread-callback-bytecode.test): the simulation thread delivers
// cbValueChange (38.36.1) for the worker's writes once the callback returns,
// and a worker started from that callback acts for the simulation too. The
// native tier does not deliver cbValueChange for a variable that no design
// process writes yet.
// CHECK: worker t=0 q=0 error=0
// CHECK-NEXT: callback t=0 q=1
// CHANGE-NEXT: change t=0 q=1
// CHANGE-NEXT: worker in change q=1
// CHECK-NEXT: worker outside handle=null error=0
// CHECK-NEXT: plierror on worker=1
// CHECK-NEXT: second worker handle=null
// CHECK-NEXT: worker t=7 q=1 error=1
// CHECK-NEXT: callback t=7 q=2
// CHANGE-NEXT: change t=7 q=2
// CHANGE-NEXT: change t=7 q=4
// CHECK-NEXT: readonly t=7 q=4
// CHECK-NEXT: final q=4

//--- design.sv
module top;
  bit [7:0] q;
  import "DPI-C" function void outside_callback();
  initial #3 outside_callback();
  initial #10 $finish;
  final $display("final q=%0d", q);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>

static __thread int onWorker;

static int get(vpiHandle object) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static void put(vpiHandle object, int value, PLI_INT32 flags) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(object, &bits, &now, flags);
}

static void run(void *(*routine)(void *), void *data) {
  pthread_t worker;
  assert(!pthread_create(&worker, 0, routine, data));
  assert(!pthread_join(worker, 0));
}

static void *work(void *data) {
  int now = *(int *)data;
  onWorker = 1;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  vpi_get_time(0, &time);
  vpiHandle q = vpi_handle_by_name("top.q", 0);
  int before = get(q);
  put(q, before + 1, vpiNoDelay);
  assert(!vpi_chk_error(0));
  if (now)
    put(q, before + 3, vpiInertialDelay);
  assert(vpi_free_object(q));
  if (now)
    assert(vpi_get(vpiType, q) == vpiUndefined);
  printf("worker t=%u q=%d error=%d\n", time.low, before,
         vpi_chk_error(0) != 0);
  return 0;
}

static void *second(void *data) {
  (void)data;
  printf("second worker handle=%s\n",
         vpi_handle_by_name("top.q", 0) ? "live" : "null");
  return 0;
}

static PLI_INT32 pli_error(p_cb_data data) {
  (void)data;
  printf("plierror on worker=%d\n", onWorker);
  run(second, 0);
  return 0;
}

static void *outside(void *data) {
  (void)data;
  vpiHandle q = vpi_handle_by_name("top.q", 0);
  printf("worker outside handle=%s error=%d\n", q ? "live" : "null",
         vpi_chk_error(0));
  return 0;
}

void outside_callback(void) { run(outside, 0); }

static void *peek(void *data) {
  printf("worker in change q=%d\n", get(vpi_handle_by_name("top.q", 0)));
  return data;
}

static PLI_INT32 change(p_cb_data data) {
  printf("change t=%u q=%d\n", data->time->low, data->value->value.integer);
  if (!data->time->low)
    run(peek, 0);
  return 0;
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("readonly t=%u q=%d\n", data->time->low,
         get(vpi_handle_by_name("top.q", 0)));
  return 0;
}

static s_vpi_time slot = {vpiSimTime, 0, 0, 0};
static s_vpi_value integer = {vpiIntVal, {0}};

static PLI_INT32 callback(p_cb_data data) {
  (void)data;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  vpi_get_time(0, &time);
  int now = (int)time.low;
  vpiHandle q = vpi_handle_by_name("top.q", 0);
#ifndef NO_VALUE_CHANGE
  s_cb_data watch = {cbValueChange, change, q, &slot, &integer, 0, 0};
  if (!now)
    assert(vpi_register_cb(&watch));
#endif
  run(work, &now);
  printf("callback t=%d q=%d\n", now, get(q));
  s_cb_data next = {cbReadOnlySynch, read_only, 0, &slot, 0, 0, 0};
  if (now)
    assert(vpi_register_cb(&next));
  return 0;
}

static void startup(void) {
  s_cb_data start = {cbStartOfSimulation, callback, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&start));
  s_vpi_time time = {vpiSimTime, 0, 7, 0};
  s_cb_data later = {cbAfterDelay, callback, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&later));
  s_cb_data error = {cbPLIError, pli_error, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&error));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
