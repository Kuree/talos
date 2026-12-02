// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// CHECK: defaults separate=1 inherited=1 explicit_outer=1 generated=1 independent=1 interface=1
// CHECK-NEXT: anonymous=1 same=1 no_name=1 no_full_name=1 event=1
// CHECK-NEXT: globals direct=1 inherited=1 overridden=1 descendant=1

//--- top.sv
module independent(input logic clk);
endmodule

module anon(input logic clk);
  default clocking @(posedge clk); endclocking
endmodule

module generated(input logic clk);
  if (1) begin : branch
    default clocking cb @(posedge clk); endclocking
  end
endmodule

interface bus(input logic clk);
  default clocking cb @(posedge clk); endclocking
  global clocking other_clock @(negedge clk); endclocking
endinterface

module override_global(input logic clk);
  global clocking nearer @(negedge clk); endclocking
  independent leaf(clk);
endmodule

module top;
  logic clk;
  clocking cb @(posedge clk); endclocking
  default clocking cb;
  global clocking system_clock @(posedge clk); endclocking

  module lexical;
  endmodule
  lexical inherited();

  module explicit_outer;
    default clocking cb;
  endmodule
  explicit_outer explicit_instance();

  independent unrelated(clk);
  anon unnamed(clk);
  generated gen_inst(clk);
  bus intf(clk);
  override_global overridden(clk);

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

static vpiHandle selection(int selector, char *instance) {
  vpiHandle owner = named(instance);
  return owner ? vpi_handle(selector, owner) : 0;
}

static int selects(int selector, char *instance, char *clock) {
  return same(selection(selector, instance), named(clock));
}

void probe(void) {
  printf("defaults separate=%d inherited=%d explicit_outer=%d generated=%d "
         "independent=%d interface=%d\n",
         selects(vpiDefaultClocking, "top", "top.cb"),
         selects(vpiDefaultClocking, "top.inherited", "top.cb"),
         selects(vpiDefaultClocking, "top.explicit_instance", "top.cb"),
         selects(vpiDefaultClocking, "top.gen_inst", "top.gen_inst.branch.cb"),
         !selection(vpiDefaultClocking, "top.unrelated"),
         selects(vpiDefaultClocking, "top.intf", "top.intf.cb"));
  vpiHandle unnamed = selection(vpiDefaultClocking, "top.unnamed");
  vpiHandle scope = named("top.unnamed");
  vpiHandle clocks = scope ? vpi_iterate(vpiClockingBlock, scope) : 0;
  printf("anonymous=%d same=%d no_name=%d no_full_name=%d event=%d\n",
         unnamed && vpi_get(vpiType, unnamed) == vpiClockingBlock,
         clocks && same(unnamed, vpi_scan(clocks)),
         unnamed && !vpi_get_str(vpiName, unnamed),
         unnamed && !vpi_get_str(vpiFullName, unnamed),
         unnamed && vpi_handle(vpiClockingEvent, unnamed) != 0);
  printf("globals direct=%d inherited=%d overridden=%d descendant=%d\n",
         selects(vpiGlobalClocking, "top", "top.system_clock"),
         selects(vpiGlobalClocking, "top.unrelated", "top.system_clock"),
         selects(vpiGlobalClocking, "top.intf", "top.intf.other_clock"),
         selects(vpiGlobalClocking, "top.overridden.leaf", "top.overridden.nearer"));
}
