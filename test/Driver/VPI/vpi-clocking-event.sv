// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// CHECK: named_event=1 wrapper=1 no_stmt=1
// CHECK-NEXT: event_or=1 iff=1 posedge=1 first=1 guard=1 negedge=1 second=1 third=1 end=1
// CHECK-NEXT: real_change=1

//--- top.sv
module top;
  logic first, second, accept;
  event pulse;
  real reading;
  clocking simple @pulse;
  endclocking
  clocking mixed @(posedge first iff accept or negedge second or pulse);
  endclocking
  clocking sensor @(reading);
  endclocking
  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle named(char *name) { return vpi_handle_by_name(name, 0); }

static int same(vpiHandle left, vpiHandle right) {
  return left && right && vpi_compare_objects(left, right);
}

static int op(vpiHandle handle, int kind) {
  return handle && vpi_get(vpiType, handle) == vpiOperation &&
         vpi_get(vpiOpType, handle) == kind;
}

static vpiHandle operands(vpiHandle handle) {
  return handle ? vpi_iterate(vpiOperand, handle) : 0;
}

static vpiHandle next(vpiHandle iterator) {
  return iterator ? vpi_scan(iterator) : 0;
}

void probe(void) {
  vpiHandle simple = named("top.simple"), mixed = named("top.mixed");
  vpiHandle pulse = named("top.pulse");
  vpiHandle control = simple ? vpi_handle(vpiClockingEvent, simple) : 0;
  printf("named_event=%d wrapper=%d no_stmt=%d\n",
         control && same(vpi_handle(vpiCondition, control), pulse),
         control && vpi_get(vpiType, control) == vpiEventControl,
         control && !vpi_handle(vpiStmt, control));

  control = mixed ? vpi_handle(vpiClockingEvent, mixed) : 0;
  vpiHandle condition = control ? vpi_handle(vpiCondition, control) : 0;
  vpiHandle events = operands(condition);
  vpiHandle iff = next(events), negedge = next(events), last = next(events);
  vpiHandle iffOperands = operands(iff);
  vpiHandle posedge = next(iffOperands), guard = next(iffOperands);
  printf("event_or=%d iff=%d posedge=%d first=%d guard=%d "
         "negedge=%d second=%d third=%d end=%d\n",
         op(condition, vpiEventOrOp), op(iff, vpiIffOp),
         op(posedge, vpiPosedgeOp), same(next(operands(posedge)), named("top.first")),
         same(guard, named("top.accept")), op(negedge, vpiNegedgeOp),
         same(next(operands(negedge)), named("top.second")), same(last, pulse),
         events && !next(events));
  vpiHandle sensor = named("top.sensor");
  control = sensor ? vpi_handle(vpiClockingEvent, sensor) : 0;
  printf("real_change=%d\n",
         control && same(vpi_handle(vpiCondition, control), named("top.reading")));
}
