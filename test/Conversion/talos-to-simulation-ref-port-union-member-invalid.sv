// RUN: not talos -emit-sim %s -o - 2>&1 | FileCheck %s

// The module with the port cannot reach the X and Z bits that another member
// of the union leaves under the 2-state bits (IEEE 1800-2023 6.11.2, 7.3).
typedef struct { int a; logic l; } mixed_t;
// CHECK: error: a ref port connected to a member with 2-state bits of an untagged union with 4-state members is not supported
module child(ref mixed_t port);
  initial #1 port.a = 3;
endmodule
module top;
  union { logic [63:0] w; mixed_t m; } u;
  child c(u.m);
endmodule
