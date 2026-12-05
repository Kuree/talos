// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
//
// Ingress from inside a dispatch unit. Owner `caller` calls a context import
// (IEEE 1800-2023 35.5.3, lrm-2023.txt:64138-64139, 64304-64306), which
// changes x and then raises trigger. That wakes `reader`, a later owner of
// the same unit, which runs in the same pass of the unit under the form the
// unit selected on entry. It must read the value the call left in x:
// - step 1: a vpiNoDelay put of x (38.34, lrm-2023.txt:73564-73565);
// - step 2: an exported function call (35.7), then a put of x;
// - step 3: a force of x and of w (lrm-2023.txt:73566-73568), which
//   transfers caller and reader in the middle of the pass. reader reads the
//   forced x, and its assignment to w has no effect (10.6.2,
//   lrm-2023.txt:16462);
// - step 4: a release of x and w (lrm-2023.txt:73569-73570), then a put of
//   x. w keeps its forced value until reader assigns it again
//   (lrm-2023.txt:16488-16491).
// With the hundred filler owners the coordinator runs its owners in sweeps
// of 64-owner words, each word one unit, and caller and reader share the
// second word, reader at the later bit. The DIAG lines show that the
// coordinator ran, that the force transferred both owners and that they
// share a unit. An exported function that writes design state keeps the
// design off the coordinator, so this test calls one that does not. The
// bytecode twin is vpi-owner-revocation-dpi-ingress-bytecode.test.

// CHECK: step 1 same=41 x=41 q=42 w=41
// CHECK-NEXT: step 2 same=47 x=47 q=48 w=47
// CHECK-NEXT: step 3 same=43 x=43 q=44 w=7
// CHECK-NEXT: step 4 same=50 x=50 q=51 w=50
// CHECK-NOT: {{.}}

// DIAG: talos-owner-transfer owner={{[0-9]+}} reason=dirty time=14 units=[[UNIT:[0-9]+]]{{$}}
// DIAG-NEXT: talos-owner-transfer owner={{[0-9]+}} reason=dirty time=14 units=[[UNIT]]{{$}}
// DIAG: talos-signal-diagnostics {{.*}} eval_dispatches={{[1-9]}}

//--- design.sv
module top;
  bit go = 0, trigger = 0;
  int x = 1, w = 0, q = 0, same = 0;

  export "DPI-C" function seven;
  function int seven();
    return 7;
  endfunction
  import "DPI-C" context function void enter();

  always @(posedge go) begin : caller
    enter();
    same <= x;
  end
  always @(posedge trigger) begin : reader
    w = x;
    q <= x + 1;
  end

  for (genvar i = 0; i < 100; ++i) begin : filler
    bit clk = 0;
    int count = 0;
    always @(posedge clk) count <= count + i + 1;
    initial #2 clk = 1;
  end

  initial begin
    for (int step = 1; step <= 4; ++step) begin
      #4 go = 1;
      #1 $display("step %0d same=%0d x=%0d q=%0d w=%0d", step, same, x, q, w);
      go = 0;
      trigger = 0;
    end
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

extern int seven(void);

static void put(const char *name, int value, PLI_INT32 flags) {
  s_vpi_value v = {vpiIntVal};
  v.value.integer = value;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &v, 0, flags);
}

static int step;

void enter(void) {
  switch (++step) {
  case 1:
    put("top.x", 41, vpiNoDelay);
    break;
  case 2:
    put("top.x", 40 + seven(), vpiNoDelay);
    break;
  case 3:
    put("top.x", 43, vpiForceFlag);
    put("top.w", 7, vpiForceFlag);
    break;
  case 4:
    put("top.x", 0, vpiReleaseFlag);
    put("top.w", 0, vpiReleaseFlag);
    put("top.x", 50, vpiNoDelay);
    break;
  }
  put("top.trigger", 1, vpiNoDelay);
}
