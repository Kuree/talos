// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --top=top --vpi=full -O0 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 37.55 gives every immediate assertion an expr; 37.59 lists
// func call and sys func call as exprs. A call is the call occurrence itself.
// The value lines show a known gap, not required behavior: 37.3.5 requires
// vpi_get_value to evaluate the call, which Talos cannot do on demand yet.

// CHECK:      i1 vpiFuncCall f function=top.f
// CHECK-NEXT: i1 value: source function call has no retained invocation result
// CHECK-NEXT: i2 vpiOperation op=26
// CHECK-NEXT:   vpiRegBit
// CHECK-NEXT:   vpiOperation op=18
// CHECK-NEXT:     vpiSysFuncCall $countones
// CHECK-NEXT:     vpiConstant
// CHECK-NEXT: i2 value: source function call has no retained invocation result

//--- design.sv
module top;
  logic [3:0] v = 4'b0110;
  function automatic bit f(int a);
    return a != 0;
  endfunction
  initial begin
    i1: assert (f(1));
    i2: assert (v[1] && $countones(v) > 1);
  end
endmodule

//--- plugin.c
#include <stdio.h>
#include "vpi_user.h"
#include "sv_vpi_user.h"

static void show(vpiHandle expr, int depth) {
  int type = vpi_get(vpiType, expr);
  printf("%*s%s", depth * 2, "", vpi_get_str(vpiType, expr));
  if (type == vpiOperation)
    printf(" op=%d", vpi_get(vpiOpType, expr));
  if (type == vpiFuncCall || type == vpiSysFuncCall)
    printf(" %s", vpi_get_str(vpiName, expr));
  if (type == vpiFuncCall) {
    vpiHandle function = vpi_handle(vpiFunction, expr);
    printf(" function=%s", vpi_get_str(vpiFullName, function));
  }
  printf("\n");
  vpiHandle operands =
      type == vpiOperation ? vpi_iterate(vpiOperand, expr) : NULL;
  for (vpiHandle operand; operands && (operand = vpi_scan(operands));)
    show(operand, depth + 1);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle assertions =
      vpi_iterate(vpiAssertion, vpi_handle_by_name("top", NULL));
  for (vpiHandle assertion; assertions && (assertion = vpi_scan(assertions));) {
    char name[8];
    snprintf(name, sizeof name, "%s", vpi_get_str(vpiName, assertion));
    vpiHandle expr = vpi_handle(vpiExpr, assertion);
    if (!expr) {
      printf("%s NULL\n", name);
      continue;
    }
    printf("%s ", name);
    show(expr, 0);
    s_vpi_value value = {vpiIntVal};
    vpi_get_value(expr, &value);
    s_vpi_error_info error;
    if (vpi_chk_error(&error))
      printf("%s value: %s\n", name, error.message);
  }
  fflush(stdout);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {0};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = start;
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
