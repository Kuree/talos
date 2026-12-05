// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// A zero-delay clock put from cbReadWriteSynch (Post-NBA, IEEE 1800-2023
// 4.4.3.4, lrm-2023.txt:3632-3635) lands in the same slot (38.34,
// lrm-2023.txt:73558). Its update schedules every process sensitive to the
// clock (4.5, lrm-2023.txt:3797-3799; 9.4.2, lrm-2023.txt:14752-14753),
// including the runtime-owned consumer, which calls a task and so stays off
// the generated eval coordinator. The consumer runs in Active before the NBA
// update of valid (4.4.2.4, lrm-2023.txt:3532-3536; 4.9.4,
// lrm-2023.txt:3926-3929).
//
// CHECK: consumer valid=1
// CHECK-NEXT: final valid=0 accepted=accepted
// CHECK-NOT: {{.}}

//--- design.sv
`timescale 1ns/1ns
module top;
  logic clk;
  logic valid = 1;
  string accepted = "";

  always_ff @(posedge clk) valid <= 0;

  task automatic accept_request();
    accepted = "accepted";
  endtask

  always @(posedge clk) begin
    $display("consumer valid=%b", valid);
    if (valid) accept_request();
  end

  final $display("final valid=%b accepted=%s", valid, accepted);
endmodule

//--- plugin.c
#include <stddef.h>
#include <stdlib.h>
#include <vpi_user.h>

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {.type = vpiSimTime, .low = delay};
  s_cb_data cb = {.reason = reason, .cb_rtn = routine, .time = &time};
  if (!vpi_register_cb(&cb))
    exit(1);
}

static PLI_INT32 write_clock(p_cb_data cb) {
  (void)cb;
  vpiHandle clk = vpi_handle_by_name("top.clk", NULL);
  s_vpi_time now = {.type = vpiSimTime};
  s_vpi_value one = {.format = vpiIntVal, .value.integer = 1};
  if (!clk)
    exit(1);
  vpi_put_value(clk, &one, &now, vpiInertialDelay);
  if (vpi_chk_error(NULL))
    exit(1);
  return 0;
}

static PLI_INT32 after_delay(p_cb_data cb) {
  (void)cb;
  at(cbReadWriteSynch, 0, write_clock);
  return 0;
}

static PLI_INT32 finish(p_cb_data cb) {
  (void)cb;
  vpi_control(vpiFinish, 0);
  return 0;
}

static void startup(void) {
  at(cbAfterDelay, 5, after_delay);
  at(cbAfterDelay, 10, finish);
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
