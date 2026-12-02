// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// CHECK: phase=0 uses=1 prefix=1 actual=1
// CHECK-NEXT: phase=1 uses=1 prefix=1 actual=1
// CHECK-NEXT: phase=2 uses=1 prefix=1 actual=1
// CHECK-NEXT: phase=3 uses=1 prefix=1 actual=1

//--- top.sv
interface bus(input logic clk);
  logic data;
  clocking cb @(posedge clk);
    input data;
  endclocking
  modport view(clocking cb);
endinterface

module top;
  logic clk = 0;
  bus a(clk), b(clk);
  virtual bus.view vif;

  task automatic watch();
    @(vif.cb);
    @(vif.cb);
  endtask

  import "DPI-C" context function void probe(input int phase);
  initial begin
    if ($test$plusargs("wait-for-clocks"))
      watch();
    probe(0);
    vif = a;
    probe(1);
    vif = b;
    probe(2);
    vif = null;
    probe(3);
    $finish;
  end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static int names(vpiHandle handle, int kind, const char *name) {
  if (!handle || vpi_get(vpiType, handle) != kind)
    return 0;
  const char *text = vpi_get_str(vpiName, handle);
  return text && !strcmp(text, name);
}

static vpiHandle reference(vpiHandle control, vpiHandle *event) {
  if (!control || vpi_get(vpiType, control) != vpiEventControl)
    return 0;
  *event = vpi_handle(vpiCondition, control);
  if (!names(*event, vpiNamedEvent, "cb"))
    return 0;
  return vpi_handle(vpiPrefix, *event);
}

static int same(vpiHandle a, vpiHandle b) {
  return a && b && vpi_compare_objects(a, b);
}

void probe(int phase) {
  static vpiHandle first, second, first_event, second_event;
  if (phase == 0) {
    vpiHandle task = vpi_handle_by_name("top.watch", 0);
    vpiHandle body = task ? vpi_handle(vpiStmt, task) : 0;
    vpiHandle statements = body ? vpi_iterate(vpiStmt, body) : 0;
    if (statements) {
      first = reference(vpi_scan(statements), &first_event);
      second = reference(vpi_scan(statements), &second_event);
    }
  }
  int uses = names(first, vpiClockingBlock, "cb") &&
             names(second, vpiClockingBlock, "cb") && !same(first, second);
  vpiHandle vif = vpi_handle_by_name("top.vif", 0);
  int prefix = uses && same(vif, vpi_handle(vpiPrefix, first)) &&
               same(vif, vpi_handle(vpiPrefix, second));
  vpiHandle actual1 = uses ? vpi_handle(vpiActual, first) : 0;
  int first_error = vpi_chk_error(0);
  vpiHandle actual2 = uses ? vpi_handle(vpiActual, second) : 0;
  int second_error = vpi_chk_error(0);
  int bound = phase == 1 || phase == 2;
  int actual = !actual1 && !actual2;
  if (bound) {
    vpiHandle expected = vpi_handle_by_name(phase == 1 ? "top.a.cb" : "top.b.cb", 0);
    vpiHandle view = vif ? vpi_handle(vpiActual, vif) : 0;
    actual = same(expected, actual1) && same(expected, actual2) &&
             !same(first, expected) && !vpi_handle(vpiPrefix, expected) &&
             view && vpi_get(vpiType, view) == vpiModport;
  }
  actual = actual && uses && !first_error && !second_error &&
           vpi_get(vpiHasActual, first_event) == bound &&
           vpi_get(vpiHasActual, second_event) == bound;
  printf("phase=%d uses=%d prefix=%d actual=%d\n", phase, uses, prefix, actual);
}
