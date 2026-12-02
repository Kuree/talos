// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// CHECK: io_count=6 input=1 output=1 split=1 inout=1 escaped=1 hierarchical=1
// CHECK-NEXT: computed=1 parent=1 anonymous=1
// CHECK-NEXT: block_edges=1 inherited=1 explicit_edge=1 delay_overrides_edge=1 output=1
// CHECK-NEXT: default_delays=1 inherited_delays=1 explicit_delays=1 edge_only=1 implicit=1 step=1

//--- top.sv
module signals;
  logic link;
endmodule

module top;
  logic clk, target, bidirectional;
  logic [3:0] data;
  localparam int SKEW = 1;
  signals child();
  clocking view @(posedge clk);
    default input negedge #(SKEW + 1) output posedge #3;
    input remote = child.link;
    input #1step selected = data[3:1];
    input edge \with.dot = data;
    output drive = target;
    input #1 output #2 shared = data;
    inout both = bidirectional;
  endclocking
  default clocking @(posedge clk);
    input data;
  endclocking

  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static vpiHandle named(char *name) { return vpi_handle_by_name(name, 0); }

static int same(vpiHandle left, vpiHandle right) {
  return left && right && vpi_compare_objects(left, right);
}

static int direction(vpiHandle io, int expected) {
  return io && vpi_get(vpiType, io) == vpiClockingIODecl &&
         vpi_get(vpiDirection, io) == expected;
}

static vpiHandle expr(vpiHandle io) { return io ? vpi_handle(vpiExpr, io) : 0; }

static vpiHandle skew(vpiHandle owner, int selector) {
  vpiHandle result = owner ? vpi_handle(selector, owner) : 0;
  if (!result)
    return 0;
  if (selector == vpiOutputSkew && vpi_get(vpiType, owner) == vpiClockingIODecl)
    return result;
  return vpi_get(vpiType, result) == vpiDelayControl && !vpi_handle(vpiStmt, result)
             ? vpi_handle(vpiDelay, result) : 0;
}

static int is_delay(vpiHandle value, int expected) {
  if (!value)
    return 0;
  s_vpi_value result = {.format = vpiIntVal};
  result.value.integer = -1;
  vpi_get_value(value, &result);
  return !vpi_chk_error(0) && result.value.integer == expected;
}

static int is_step(vpiHandle value) {
  return value && vpi_get(vpiConstType, value) == vpiOneStepConst;
}

void probe(void) {
  vpiHandle block = named("top.view");
  vpiHandle scan = block ? vpi_iterate(vpiClockingIODecl, block) : 0;
  vpiHandle remote = 0, selected = 0, dotted = 0, output = 0, split = 0, both = 0;
  int count = 0;
  for (vpiHandle io; scan && (io = vpi_scan(scan)); ++count) {
    const char *name = vpi_get_str(vpiName, io);
    if (!name)
      continue;
    if (!strcmp(name, "remote")) remote = io;
    if (!strcmp(name, "selected")) selected = io;
    if (!strcmp(name, "with.dot")) dotted = io;
    if (!strcmp(name, "drive")) output = io;
    if (!strcmp(name, "shared")) split = io;
    if (!strcmp(name, "both")) both = io;
  }
  vpiHandle data = named("top.data");
  printf("io_count=%d input=%d output=%d split=%d inout=%d escaped=%d hierarchical=%d\n",
         count, direction(remote, vpiInput),
         direction(output, vpiOutput) && same(expr(output), named("top.target")),
         direction(split, vpiInout) && same(expr(split), data),
         direction(both, vpiInout) && same(expr(both), named("top.bidirectional")),
         direction(dotted, vpiInput) && same(expr(dotted), data),
         same(expr(remote), named("top.child.link")));
  vpiHandle part = expr(selected);
  vpiHandle top = named("top");
  vpiHandle unnamed = top ? vpi_handle(vpiDefaultClocking, top) : 0;
  scan = unnamed ? vpi_iterate(vpiClockingIODecl, unnamed) : 0;
  vpiHandle unnamedData = scan ? vpi_scan(scan) : 0;
  printf("computed=%d parent=%d anonymous=%d\n",
         part && vpi_get(vpiType, part) == vpiPartSelect && vpi_get(vpiSize, part) == 3,
         part && same(vpi_handle(vpiParent, part), data),
         direction(unnamedData, vpiInput) && same(expr(unnamedData), data) && !vpi_scan(scan));
  printf("block_edges=%d inherited=%d explicit_edge=%d delay_overrides_edge=%d output=%d\n",
         block && vpi_get(vpiInputEdge, block) == vpiNegedge &&
             vpi_get(vpiOutputEdge, block) == vpiPosedge,
         remote && both && vpi_get(vpiInputEdge, remote) == vpiNegedge &&
             vpi_get(vpiOutputEdge, remote) == vpiNoEdge &&
             vpi_get(vpiInputEdge, both) == vpiNegedge &&
             vpi_get(vpiOutputEdge, both) == vpiPosedge,
         dotted && vpi_get(vpiInputEdge, dotted) == vpiAnyEdge,
         split && vpi_get(vpiInputEdge, split) == vpiNoEdge &&
             vpi_get(vpiOutputEdge, split) == vpiNoEdge,
         output && vpi_get(vpiOutputEdge, output) == vpiPosedge &&
             vpi_get(vpiInputEdge, output) == vpiNoEdge);
  printf("default_delays=%d inherited_delays=%d explicit_delays=%d edge_only=%d implicit=%d step=%d\n",
         is_delay(skew(block, vpiInputSkew), 2) && is_delay(skew(block, vpiOutputSkew), 3),
         is_delay(skew(remote, vpiInputSkew), 2) && is_delay(skew(output, vpiOutputSkew), 3),
         is_delay(skew(split, vpiInputSkew), 1) && is_delay(skew(split, vpiOutputSkew), 2),
         dotted && !vpi_handle(vpiInputSkew, dotted),
         is_step(skew(unnamedData, vpiInputSkew)) && is_delay(skew(unnamed, vpiOutputSkew), 0),
         is_step(skew(selected, vpiInputSkew)));
}
