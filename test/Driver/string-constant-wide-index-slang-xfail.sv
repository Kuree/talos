// XFAIL: *
// RUN: %talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.16.3: str.getc(j) is str[j], whose index is the int
// argument of getc, so a wider index is its low 32 bits (10.8) and
// P[40'h1_0000_0002] is P[2]. A run-time read already converts it; slang's
// constant evaluation reports the index out of bounds and folds it to 0
// (tmp/slang-upstream/ISSUES.md row 47).
module top;
  localparam string P = "abcdef";
  localparam bit [39:0] K = 40'h1_0000_0002;
  localparam int V = P[K];
  string s = "abcdef";
  initial $display("const %0d runtime %0d", V, s[K]);
endmodule

// CHECK: const 99 runtime 99
