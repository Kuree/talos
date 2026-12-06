// XFAIL: *
// RUN: %talos --std=1800-2023 -emit-talos %s | FileCheck %s

// IEEE 1800-2023 19.3 restricts constructor formals (lrm-2023.txt:37804–37812).
// Section 19.8.1 prohibits only the output direction on sample formals
// (40241–40247). The grammar defines output and inout separately (48249).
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
