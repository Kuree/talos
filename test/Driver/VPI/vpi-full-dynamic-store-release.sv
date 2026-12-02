// RUN: %target_clang %target_pic -c %S/Inputs/vpi-full-dynamic-store-release.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos -O1 --vpi=full --native-scheduler=eval --mlir-timing %s %t.o -o %t.exe 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t.exe | FileCheck %s --match-full-lines

// Under writable VPI the always_comb's store through a dynamic index
// (`v[i] = 1'b1`) runs in the generated evaluator, not at a runtime
// checkpoint.
// PLAN-NOT: checkpoint admission:{{.*}}runtime-state-access
// PLAN: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=0
// PLAN-NOT: checkpoint admission:{{.*}}runtime-state-access

// Talos retains an always_comb's writes as a continuous contribution, so a
// release reestablishes the value the always_comb last computed, as IEEE
// 1800-2023 10.6.2 requires for a variable "driven by a continuous
// assignment". A put with vpiForceFlag or vpiReleaseFlag acts as a procedural
// force or release (38.34: "same as the SystemVerilog procedural force").
// i changes only after time zero, so each release follows an evaluation in
// the generated evaluator with no input change in between: it must restore
// the bit that evaluation set through the dynamic index, not only its
// `v = '0`. A vpiNoDelay put "shall be set to the passed value with no delay"
// (38.34) and holds until the next change of i reevaluates the always_comb.
// Each line shows v as the design and as vpi_get_value read it.
// --two-state makes v and i 2-state (X/Z and initial values become zero);
// every printed value is known, so the prints are the same. The runtime then
// binds no retained unknown plane, and the generated evaluator must retain
// only v's value and mask.
// CHECK: selected 04 04
// CHECK-NEXT: forced a5 a5
// CHECK-NEXT: released 04 04
// CHECK-NEXT: moved 20 20
// CHECK-NEXT: released again 20 20
// CHECK-NEXT: deposited 3c 3c
// CHECK-NEXT: recomputed 02 02

module top;
  logic [7:0] v;
  logic [2:0] i;
  always_comb begin
    v = '0;
    v[i] = 1'b1;
  end
  // A noncontext import may not access design objects; a context import can,
  // through VPI (35.5.3).
  import "DPI-C" context function int force_v(input int bits);
  import "DPI-C" context function int release_v();
  import "DPI-C" context function int deposit_v(input int bits);
  import "DPI-C" context function int read_v();
  initial begin
    #1 i = 2;
    #1 $display("selected %h %h", v, 8'(read_v()));
    if (force_v('ha5) != 0) $fatal(1, "force failed");
    #1 $display("forced %h %h", v, 8'(read_v()));
    if (release_v() != 0) $fatal(1, "release failed");
    #1 $display("released %h %h", v, 8'(read_v()));
    i = 5;
    #1 $display("moved %h %h", v, 8'(read_v()));
    if (force_v('h5a) != 0 || release_v() != 0) $fatal(1, "second force failed");
    #1 $display("released again %h %h", v, 8'(read_v()));
    if (deposit_v('h3c) != 0) $fatal(1, "deposit failed");
    #1 $display("deposited %h %h", v, 8'(read_v()));
    i = 1;
    #1 $display("recomputed %h %h", v, 8'(read_v()));
    $finish;
  end
endmodule
