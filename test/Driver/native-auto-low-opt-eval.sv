// RUN: talos -O0 --vpi=off --mlir-timing -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s
// RUN: talos -O1 --vpi=off --mlir-timing -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s

// The default auto scheduler selects the generated eval form where its
// admission proof succeeds, and that proof needs the static-state/NBA and
// superstep plans. The driver requests them for auto at every optimization
// level, as it does for an explicit eval or AOT scheduler, so a design that
// the explicit eval scheduler accepts at -O0 and -O1 also gets the eval form by
// default there. The plans are requested by the driver's option resolution,
// so this is a driver test rather than a talos-opt one.

// CHECK: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1
// CHECK: talos eval executor inventory: tier1=2 tier2=0 runtime_checkpoints=0

module native_auto_low_opt_eval;
  bit clock;
  logic [1:0] count;
  logic total;
  wire both;
  and gate(both, count[0], count[1]);
  always #5 clock = !clock;
  always_ff @(posedge clock) begin
    count <= count + 2'd1;
    total <= total ^ both;
  end
  initial #100 $finish;
endmodule
