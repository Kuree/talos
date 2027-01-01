// XFAIL: *
// RUN: %talos --std=1800-2023 -emit-talos %s | FileCheck %s

// IEEE 1800-2023 19.3 restricts constructor formals.
// Section 19.8.1 prohibits only the output direction on sample formals.
// The grammar defines output and inout separately (IEEE 1800-2023 23.2.2.2).
// Slang v12.2 applies the constructor's inout restriction to sample formals.
module sample_inout;
  int value;
  covergroup cg with function sample(inout int sample_value);
    cp: coverpoint sample_value;
  endgroup
  cg cov;
  initial begin
    cov = new;
    cov.sample(value);
  end
endmodule

// CHECK: talos.sv.symbol.formal_argument
// CHECK-SAME: is_coverage_sample_formal
