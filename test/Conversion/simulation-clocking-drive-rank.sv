// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto sim-opt-level=1' | FileCheck %s

// IEEE 1800-2023 4.6(b), 14.16.2: of two synchronous drives of one clocking
// output maturing in the same Re-NBA region, the last one executed is the
// value driven. Each drive runs in its own spawned helper. The helpers share
// one scheduler rank, so ready helpers run in their creation order, which is
// the order the drives executed, not in the order of their symbol names.
module clocking_drive_rank;
  logic clk = 0;
  logic [7:0] s;
  always #5 clk = ~clk;
  default clocking cb @(posedge clk);
    output s;
  endclocking
  initial begin
    ##2;
    cb.s <= 8'd1;
    cb.s <= 8'd2;
    ##2;
    $display("s=%0d", s);
    $finish;
  end
endmodule

// The initial rank is field 8 of a spawn plan.
// CHECK-LABEL: llvm.mlir.global internal constant @{{.*}}$clocking_output.{{[0-9]+}}.__talos_spawn_plan()
// CHECK: llvm.insertvalue %{{.*}}[7]
// CHECK-NEXT: llvm.mlir.constant([[RANK:[0-9]+]] : i32) : i32
// CHECK-NEXT: llvm.insertvalue %{{.*}}[8]
// CHECK-LABEL: llvm.mlir.global internal constant @{{.*}}$clocking_output.{{[0-9]+}}.__talos_spawn_plan()
// CHECK: llvm.insertvalue %{{.*}}[7]
// CHECK-NEXT: llvm.mlir.constant([[RANK]] : i32) : i32
// CHECK-NEXT: llvm.insertvalue %{{.*}}[8]
