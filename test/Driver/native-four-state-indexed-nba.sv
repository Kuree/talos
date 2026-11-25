// RUN: talos -O3 --vpi=off --clocked-kernels=off --mlir-verify-each %s -o %t.native
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.native > %t.out 2> %t.diag && FileCheck %s --check-prefix=COUNT < %t.diag
// RUN: talos -O0 --vpi=off --native-scheduler=generic %s -o %t.ref && %t.ref | diff -u %t.out -
// RUN: FileCheck %s < %t.out
// RUN: talos -O3 --vpi=off --clocked-kernels=off --dump-ir-after=materialize-native-processes --dump-ir-path=%t.mlirbc %s -o %t.ir
// RUN: talos-opt %t.mlirbc --verify-each | FileCheck %s --check-prefix=IR

// Exercise the generated accumulator directly. Clocked-kernel fusion can
// otherwise eliminate these private NBAs before they reach this lowering.
module native_four_state_indexed_nba;
  bit clk, pulse;
  logic [15:0] q = '0;
  logic signed [6:0] idx = 1;
  logic data = 1'bz;
  logic [15:0] sampled;
  always @(posedge clk) sampled <= q;
  int tail, count;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) begin
    fork tail <= count; join_none
  end
  always @(posedge clk) begin
    // A second capture equal to CURRENT must still restore the bit after
    // an earlier capture of 1 at this same edge (4.6(b), 10.4.2).
    if (pulse) q[idx] <= 1'b1;
    q[idx] <= data;
  end
  initial begin
    repeat (20) @(negedge clk);
    $display("first=%b", q);
    pulse = 1;
    @(negedge clk);
    $display("restored=%b", q);
    pulse = 0;
    idx = -2;
    data = 1'bx;
    @(negedge clk);
    $display("low=%b", q);
    idx = 15;
    data = 1'bx;
    @(negedge clk);
    $display("high=%b", q);
    // Clearing X to known zero changes only the unknown plane.
    data = 0;
    @(negedge clk);
    $display("known=%b", q);
    idx = 'x;
    @(negedge clk);
    $display("invalid=%b sampled=%b tail=%0d", q, sampled, tail);
    $finish;
  end
endmodule

// CHECK: first=00000000000000z0
// CHECK-NEXT: restored=00000000000000z0
// CHECK-NEXT: low=00000000000000z0
// CHECK-NEXT: high=x0000000000000z0
// CHECK-NEXT: known=00000000000000z0
// CHECK-NEXT: invalid=00000000000000z0 sampled=00000000000000z0 tail=24
// COUNT: aot_nba_commits=58 aot_nba_batches=

// Unknown bits in CURRENT remain observable even when the new payload is known.
// IR: [[U:%[0-9]+]] = schedule.state.load @__talos_state_unknown[{{[0-9]+}}] {{.*}}latch_destination{{.*}} : i16
// IR-NEXT: [[EXT:%[0-9]+]] = arith.extui [[U]] : i16 to i64
// IR-NEXT: [[UXOR:%[0-9]+]] = arith.xori {{%[0-9]+}}, [[EXT]]
// IR-NEXT: [[DELTA:%[0-9]+]] = arith.ori {{%[0-9]+}}, [[UXOR]]
// IR: [[ROOT:%[0-9]+]] = arith.andi [[DELTA]],
// IR-NEXT: [[SELECTED:%[0-9]+]] = arith.andi [[ROOT]],
// IR: [[DIRTY:%[0-9]+]] = schedule.nba.index.load @__talos_aot_nba_dirty_roots_v1{{.*}}canonical_capture
// IR: [[PENDING:%[0-9]+]] = arith.andi [[DIRTY]],
// IR-NEXT: [[NEEDED:%[0-9]+]] = arith.ori [[SELECTED]], [[PENDING]]
// IR-NEXT: arith.cmpi ne, [[NEEDED]],
