// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos -O3 --vpi=full --execution-tier=native %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim > %t/output
// RUN: FileCheck %s < %t/output
// RUN: timeout 300 %t/sim +uncertified | FileCheck %s --check-prefix=UNCERTIFIED
//
// CHECK: clock=1 q=0
// CHECK-NEXT: clock=0 q=0
// CHECK-NEXT: clock=1 q=0
// CHECK-NEXT: q=1 clock=1 input=1
// CHECK-NEXT: NBA q=2 input=2
// CHECK-NEXT: NBA q=12 input=2
// CHECK-NEXT: SV q=1 sampled=2 unrelated=32 net=1 wakes=1
// CHECK-NEXT: clock=0 q=1
// CHECK-NEXT: clock=1 q=1
// CHECK-NEXT: q=2 clock=1 input=2
// CHECK-NEXT: NBA q=3 input=3
// CHECK-NEXT: NBA q=13 input=3
// CHECK-NEXT: SV q=2 sampled=3 unrelated=33 net=1 wakes=2
// CHECK-NOT: {{.}}
//
// UNCERTIFIED: declined uncertified native writers
// UNCERTIFIED-NOT: {{.}}

//--- design.sv
module top;
  bit clk = 0;
  bit [7:0] input_value = 1, q = 0, sampled = 0, unrelated = 0;
  logic [7:0] nba_q;
  bit driver = 0;
  wire wake_net = driver;
  wire [7:0] uncertified_net = q;
  int wakes = 0;

  always @(posedge clk) begin
    q = input_value;
    sampled = input_value;
    nba_q <= sampled;
    nba_q <= sampled + 10;
  end

  always @(posedge wake_net) wakes++;

  initial begin
    if ($test$plusargs("uncertified")) $finish;
    #2 clk = 0;
    #2 clk = 1;
    #1 $display("SV q=%0d sampled=%0d unrelated=%0d net=%0d wakes=%0d",
                q, sampled, unrelated, wake_net, wakes);
    driver = 1;
    #1 driver = 0;
    #1 clk = 0;
    #1 clk = 1;
    #1 $display("SV q=%0d sampled=%0d unrelated=%0d net=%0d wakes=%0d",
                q, sampled, unrelated, wake_net, wakes);
    $finish;
  end
endmodule

//--- plugin.c
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <vpi_user.h>

static vpiHandle clock_handle, q, input_value, unrelated, wake_net;

static void fail(const char *operation) {
  s_vpi_error_info error = {0};
  vpi_chk_error(&error);
  vpi_printf("%s failed: %s\n", operation,
             error.message ? error.message : "no VPI error");
  exit(1);
}

static vpiHandle lookup(char *name) {
  vpiHandle object = vpi_handle_by_name(name, NULL);
  if (!object)
    fail(name);
  return object;
}

static int read_value(vpiHandle object) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(object, &value);
  s_vpi_error_info error = {0};
  if (vpi_chk_error(&error))
    fail("read");
  return value.value.integer;
}

static void put(vpiHandle object, int number) {
  s_vpi_value value = {.format = vpiIntVal, .value.integer = number};
  vpi_put_value(object, &value, NULL, vpiNoDelay);
  s_vpi_error_info error = {0};
  if (vpi_chk_error(&error))
    fail("put");
  if (read_value(object) != number)
    fail("put readback");
}

static PLI_INT32 clock_changed(p_cb_data event) {
  int clock = read_value(event->obj);
  vpi_printf("clock=%d q=%d\n", clock, read_value(q));
  if (event->value->value.integer != clock)
    fail("clock sample");
  if (clock)
    put(unrelated, 9);
  return 0;
}

static PLI_INT32 q_changed(p_cb_data event) {
  int value = read_value(event->obj);
  vpi_printf("q=%d clock=%d input=%d\n", value, read_value(clock_handle),
             read_value(input_value));
  if (event->value->value.integer != value)
    fail("register sample");
  put(input_value, value + 1);
  put(wake_net, 1);
  return 0;
}

static PLI_INT32 nba_changed(p_cb_data event) {
  int value = read_value(event->obj);
  vpi_printf("NBA q=%d input=%d\n", value, read_value(input_value));
  if (event->value->value.integer != value)
    fail("NBA sample");
  put(unrelated, value + 20);
  return 0;
}

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data),
                  const char *operation) {
  s_vpi_time time = {.type = vpiSuppressTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data change = {.reason = cbValueChange, .cb_rtn = routine,
                      .obj = object, .time = &time, .value = &value};
  if (!vpi_register_cb(&change))
    fail(operation);
}

static PLI_INT32 start(p_cb_data event) {
  (void)event;
  clock_handle = lookup("top.clk");
  q = lookup("top.q");
  input_value = lookup("top.input_value");
  unrelated = lookup("top.unrelated");
  wake_net = lookup("top.wake_net");
  s_vpi_vlog_info info;
  if (!vpi_get_vlog_info(&info))
    fail("vlog info");
  for (int i = 0; i < info.argc; ++i) {
    if (strcmp(info.argv[i], "+uncertified") != 0)
      continue;
    s_vpi_time time = {.type = vpiSuppressTime};
    s_vpi_value value = {.format = vpiSuppressVal};
    s_cb_data change = {.reason = cbValueChange, .cb_rtn = q_changed,
                        .obj = lookup("top.uncertified_net"),
                        .time = &time, .value = &value};
    if (vpi_register_cb(&change))
      fail("accepted uncertified native writers");
    s_vpi_error_info error = {0};
    if (!vpi_chk_error(&error) ||
        !strstr(error.message, "certified writer path"))
      fail("uncertified registration");
    vpi_printf("declined uncertified native writers\n");
    return 0;
  }
  watch(clock_handle, clock_changed, "clock registration");
  watch(q, q_changed, "register registration");
  watch(lookup("top.nba_q"), nba_changed, "NBA registration");
  put(clock_handle, 1);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  if (!vpi_register_cb(&callback))
    fail("startup registration");
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
