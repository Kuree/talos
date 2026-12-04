// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim 2> %t/stderr | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t/stderr
// RUN: not talos --vpi=full %t/design.sv -o %t/without-library 2>&1 | FileCheck %s --check-prefix=NOLIB

// IEEE 1800-2023 36.9.1: a startup routine registers a user-defined system
// task. Its compiletf runs once per call site (36.8.2) before the
// cbEndOfCompile callbacks (36.10.2), which alone may change values (vpiCompile
// is 1); calltf runs at each execution (36.8.3). Both receive the registered
// user_data (36.8.4) and find their call with vpi_handle(vpiSysTfCall, NULL)
// (37.42 detail 3): a vpiSysTaskCall (57) whose vpiUserDefn is true and whose
// vpiUserSystf is the registration (detail 5); a built-in call's vpiUserDefn
// is false. A call keeps its own user data across executions (38.33, 38.14).
// 36.3.2 lets a registration override a built-in; Slang keeps the built-in
// bound, which the simulator reports at startup.
// WARN: warning: VPI registration of $display does not override the built-in system task or function of that name; the built-in runs
// CHECK: compiletf probe-data: put refused in state 1
// CHECK-NEXT: compiletf probe-data: put refused in state 1
// CHECK-NEXT: compiletf probe-data: put refused in state 1
// CHECK-NEXT: before cbEndOfCompile: compiletf $probe 3 $invert 1 $finish_now 1

// 9.2.2.2.1: "The arguments of the task calls are added to the sensitivity
// list" of an always_comb. Its calltf writes b (38.34), which the second
// always_comb reads in the same time slot.
// CHECK-NEXT: b=1111 c=1110
// CHECK-NEXT: b=1100 c=1101
// CHECK-NEXT: b=10x1 c=10x0

// 37.42 detail 8: a string literal is a vpiConstant of vpiConstType
// vpiStringConst (6), an omitted argument a vpiOperation of vpiOpType vpiNullOp
// (36), null a vpiConstant of vpiConstType vpiNullConst (11); the calltf reads
// automatic variables of every enclosing scope (37.43).
// CHECK-NEXT: built-in call
// CHECK-NEXT: calltf probe-data: $probe type 57 user 1 registered $probe execution 1
// CHECK-NEXT:   top.outer.x = 1
// CHECK-NEXT:   string "ab"
// CHECK-NEXT:   operation 36
// CHECK-NEXT:   constant type 11
// CHECK-NEXT:   top.outer.inner.z = 3
// CHECK-NEXT:   statement $display user 0
// CHECK-NEXT:   statement $probe user 1
// CHECK-NEXT: calltf probe-data: $probe type 57 user 1 registered $probe execution 1
// CHECK-NEXT:   module top
// CHECK-NEXT: calltf probe-data: $probe type 57 user 1 registered $probe execution 1
// CHECK-NEXT:   top.s = 9
// CHECK-NEXT: calltf probe-data: $probe type 57 user 1 registered $probe execution 2
// CHECK-NEXT:   top.s = 9

// A calltf that finishes the simulation (38.4) ends it at the call.
// CHECK-NOT: executed after vpiFinish

// An executable links every startup library it runs; without one, no
// registration can bind the name.
// NOLIB: error: unknown system name '$invert'

//--- design.sv
module top;
  logic [3:0] a = 4'b0000, b, c;
  int s = 9;
  always_comb $invert(a, b);
  always_comb c = b ^ 4'b0001;
  initial begin : outer
    automatic int x = 1;
    #1 $display("b=%b c=%b", b, c);
    a = 4'b0011;
    #1 $display("b=%b c=%b", b, c);
    a = 4'b01x0;
    #1 $display("b=%b c=%b", b, c);
    begin : inner
      automatic int z = 3;
      $display("built-in call");
      $probe(x, "ab", , null, z);
    end
    $probe(top);
    repeat (2) $probe(s);
    $finish_now;
    $display("executed after vpiFinish");
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static int probeSites, invertSites, finishSites;

static PLI_INT32 compileInvert(PLI_BYTE8 *data) {
  (void)data;
  ++invertSites;
  return 0;
}

static PLI_INT32 invert(PLI_BYTE8 *data) {
  (void)data;
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  vpiHandle from = vpi_scan(args), to = vpi_scan(args);
  vpi_release_handle(args);
  s_vpi_value value = {vpiBinStrVal};
  vpi_get_value(from, &value);
  char bits[8];
  snprintf(bits, sizeof bits, "%s", value.value.str);
  for (char *bit = bits; *bit; ++bit)
    *bit = *bit == '0' ? '1' : *bit == '1' ? '0' : *bit;
  value.value.str = bits;
  vpi_put_value(to, &value, NULL, vpiNoDelay);
  return 0;
}

static PLI_INT32 compileProbe(PLI_BYTE8 *data) {
  ++probeSites;
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  vpiHandle first = vpi_scan(args);
  vpi_release_handle(args);
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 5;
  vpi_put_value(first, &value, NULL, vpiNoDelay);
  s_vpi_error_info error;
  if (vpi_chk_error(&error))
    printf("compiletf %s: put refused in state %d\n", data, (int)error.state);
  return 0;
}

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle call = vpi_handle(vpiSysTfCall, NULL);
  s_vpi_systf_data info;
  vpi_get_systf_info(vpi_handle(vpiUserSystf, call), &info);
  long count = (long)vpi_get_userdata(call) + 1;
  vpi_put_userdata(call, (void *)count);
  printf("calltf %s: %s type %d user %d registered %s execution %ld\n", data,
         vpi_get_str(vpiName, call), (int)vpi_get(vpiType, call),
         (int)vpi_get(vpiUserDefn, call), info.tfname, count);
  vpiHandle args = vpi_iterate(vpiArgument, call);
  for (vpiHandle arg; (arg = vpi_scan(args));) {
    int type = vpi_get(vpiType, arg);
    s_vpi_value value = {vpiIntVal};
    if (type == vpiConstant && vpi_get(vpiConstType, arg) == vpiStringConst) {
      value.format = vpiStringVal;
      vpi_get_value(arg, &value);
      printf("  string \"%s\"\n", value.value.str);
    } else if (type == vpiConstant) {
      printf("  constant type %d\n", (int)vpi_get(vpiConstType, arg));
    } else if (type == vpiOperation) {
      printf("  operation %d\n", (int)vpi_get(vpiOpType, arg));
    } else if (type == vpiModule) {
      printf("  module %s\n", vpi_get_str(vpiFullName, arg));
    } else {
      vpi_get_value(arg, &value);
      printf("  %s = %d\n", vpi_get_str(vpiFullName, arg),
             (int)value.value.integer);
    }
  }
  vpiHandle block = vpi_handle(vpiScope, call);
  if (!strcmp(vpi_get_str(vpiFullName, block), "top.outer.inner")) {
    vpiHandle statements = vpi_iterate(vpiStmt, block);
    for (vpiHandle statement; (statement = vpi_scan(statements));)
      printf("  statement %s user %d\n", vpi_get_str(vpiName, statement),
             (int)vpi_get(vpiUserDefn, statement));
  }
  return 0;
}

static PLI_INT32 compileFinish(PLI_BYTE8 *data) {
  (void)data;
  ++finishSites;
  return 0;
}

static PLI_INT32 finishNow(PLI_BYTE8 *data) {
  (void)data;
  vpi_control(vpiFinish, 0);
  return 0;
}

static PLI_INT32 endOfCompile(p_cb_data data) {
  (void)data;
  printf("before cbEndOfCompile: compiletf $probe %d $invert %d $finish_now %d\n",
         probeSites, invertSites, finishSites);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data tasks[] = {
      {vpiSysTask, 0, "$invert", invert, compileInvert, 0, 0},
      {vpiSysTask, 0, "$probe", probe, compileProbe, 0, "probe-data"},
      {vpiSysTask, 0, "$finish_now", finishNow, compileFinish, 0, 0},
      {vpiSysTask, 0, "$display", finishNow, 0, 0, 0},
  };
  for (unsigned i = 0; i < sizeof tasks / sizeof tasks[0]; ++i)
    vpi_register_systf(&tasks[i]);
  s_cb_data end = {cbEndOfCompile, endOfCompile};
  vpi_register_cb(&end);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
