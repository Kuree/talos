// RUN: talos -O0 --vpi=full --dump-ir-after=finalize-native-functions --dump-ir-path=%t.mlir %s -o %t.dump
// RUN: FileCheck %s --implicit-check-not=context_create_for_design < %t.mlir

// A native executable can use its compiler-validated reflection database
// while retaining full VPI access.
// CHECK: llvm.func @talos_rt_v1_context_create_embedded_design(
// CHECK: llvm.call @talos_rt_v1_context_create_embedded_design(
module native_embedded_full_design_validation;
  bit value;
  initial begin
    value = 1;
    #5 $finish;
  end
endmodule
