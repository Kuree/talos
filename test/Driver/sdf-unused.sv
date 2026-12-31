// RUN: talos -O3 %s -o %t
// RUN: %llvm_dist/bin/llvm-nm --defined-only -C %t | FileCheck %s --implicit-check-not=talos_rt_v1_sdf_annotate --implicit-check-not=talos::sdf::Annotator
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %llvm_dist/bin/llvm-nm --defined-only -C %t.bc | FileCheck %s --implicit-check-not=talos_rt_v1_sdf_annotate --implicit-check-not=talos::sdf::Annotator
// CHECK: main
module top;
  initial #1 $display("done");
endmodule
