// RUN: not talos %s -o %t.exe 2>&1 | FileCheck %s

// One delay holds for both parts (IEEE 1800-2023 10.3.3). The runtime schedules
// the bits of a net, another process assigns a string, and nothing joins them.
// Without a delay the assignment works.

module top;
  struct { logic [7:0] n; string s; } x;
  wire [7:0] w, v;
  string t, u;
  assign '{v, u} = x;
  // CHECK: mixed-error.sv":[[#@LINE+1]]:{{.*}}error: a delayed continuous assignment to a net together with a variable that isn't made of bits is not supported
  assign #4 '{w, t} = x;
endmodule
// CHECK-NOT: error:
