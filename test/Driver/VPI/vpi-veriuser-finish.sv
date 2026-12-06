// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim +callback > %t/callback.log 2>&1
// RUN: FileCheck %s --check-prefix=CALLBACK < %t/callback.log
// RUN: %t/sim > %t/task.log 2>&1
// RUN: FileCheck %s --check-prefix=TASK < %t/task.log

// IEEE 1800-2023 9.2.3 (line 14226) names tf_dofinish alongside
// vpi_control(vpiFinish). 38.4 (lines 71263–71266) executes $finish
// upon return of the application routine.
// CALLBACK: callback finish returned 1
// CALLBACK: final ran at 1
// TASK: task finish returned 1
// TASK: final ran at 2

//--- design.sv
`timescale 1ns/1ns
module top;
  initial begin
    #2;
    if (!$test$plusargs("callback")) begin
      $legacy_finish;
      $fatal(1, "system task did not finish the simulation");
    end
    $fatal(1, "callback did not finish the simulation");
  end

  final $display("final ran at %0t", $time);
endmodule

//--- plugin.c
#include "veriuser.h"
#include "vpi_user.h"
#include <stdio.h>
#include <string.h>

static PLI_INT32 finish_callback(p_cb_data data) {
  fprintf(stderr, "callback finish returned %d\n", tf_dofinish());
  return 0;
}

static PLI_INT32 finish_task(PLI_BYTE8 *data) {
  fprintf(stderr, "task finish returned %d\n", tf_dofinish());
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  s_vpi_vlog_info info;
  if (vpi_get_vlog_info(&info) && info.argc > 1 &&
      strcmp(info.argv[1], "+callback") == 0) {
    s_vpi_time delay = {.type = vpiSimTime, .low = 1};
    s_cb_data callback = {
        .reason = cbAfterDelay, .cb_rtn = finish_callback, .time = &delay};
    vpi_register_cb(&callback);
  }
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {
      .type = vpiSysTask, .tfname = "$legacy_finish", .calltf = finish_task};
  vpi_register_systf(&task);
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
