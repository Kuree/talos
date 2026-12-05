// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos --vpi=read -O3 --top=top %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim | FileCheck %s

// CHECK: nested export called
// CHECK-NEXT: root 2
// CHECK-NEXT: leaf 5
// CHECK-NEXT: root 5
// CHECK-NEXT: done

//--- design.sv
module leaf(input logic clk);
  export "DPI-C" function write_clock;
  function automatic void write_clock();
    top.clk = 1;
    top.clk = 0;
  endfunction

  leaf_check: assert property (@(posedge clk) 1'b1) $display("leaf %0t", $time);
endmodule

module top;
  logic clk = 0;
  leaf u(clk);
  always #5 clk = ~clk;
  root_check: assert property (@(posedge clk) 1'b1) $display("root %0t", $time);

  import "DPI-C" context function void pulse();
  initial begin
    #2 pulse();
    #5 $display("done");
    $finish;
  end
endmodule


//--- plugin.c
#include "svdpi.h"
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

extern void write_clock(void);

static PLI_INT32 on_scope(p_cb_data callback) {
  assert(callback->reason == cbInteractiveScopeChange);
  svScope scope = svGetScopeFromName("top.u");
  assert(scope);
  svScope previous = svSetScope(scope);
  assert(previous);
  write_clock();
  svSetScope(previous);
  puts("nested export called");
  return 0;
}

void pulse(void) {
  s_cb_data change = {.reason = cbInteractiveScopeChange, .cb_rtn = on_scope};
  assert(vpi_register_cb(&change));

  vpiHandle scope = vpi_handle_by_name("top.u", NULL);
  assert(scope);
  assert(vpi_control(vpiSetInteractiveScope, scope));
}
