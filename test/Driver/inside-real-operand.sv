// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// If one operand of a set membership is real, each integral operand, also an
// element of an array, is converted to real from its own type (IEEE 1800-2023
// 11.4.13, 11.8.2). Bits that are X or Z become zero (6.12.1).
module top;
  typedef enum int {LOW = -3} level_t;
  real r;
  shortreal sr;
  int n = -3;
  int unsigned u = 32'hfffffffd;
  int q[$] = '{-3}, d[] = '{-3}, a[int] = '{4: -3};
  byte f[1] = '{-3};
  int queues[2][$] = '{'{1}, '{-3}};
  level_t levels[$] = '{LOW};
  bit signed [69:0] wide[1] = '{-3};
  int unsigned uq[$] = '{32'hfffffffd};
  bit [63:0] uw[$] = '{64'hffff_ffff_ffff_fffd};
  logic signed [3:0] x[$] = '{4'sb110x};
  logic [3:0] ux[1] = '{4'b1x00};
  real reals[$] = '{-3.0, 2.5};
  shortreal shorts[$] = '{-3.0, 0.1};

  // Each pair is the result of the statement and of the operator.
`define SHOW(value, set) \
  case (value) inside set: $write(" 1"); default: $write(" 0"); endcase \
  $write("%b", (value) inside {set});

  initial begin
    // CHECK: signed 11 11 11 11 11 11 11
    $write("signed");
    r = -3.0;
    `SHOW(r, q)
    `SHOW(r, d)
    `SHOW(r, a)
    `SHOW(r, f)
    `SHOW(r, queues)
    `SHOW(r, levels)
    `SHOW(r, wide)
    // CHECK-NEXT: unsigned 00 00 1 0 11 00 1
    $write("\nunsigned");
    `SHOW(r, uq)
    `SHOW(r, uw)
    // The sign of an item does not depend on that of the others.
    $write(" %b %b", r inside {uq, q}, r inside {uq, u, 32'd4});
    r = 4294967293.0;
    `SHOW(r, uq)
    `SHOW(r, q)
    $write(" %b", r inside {q, uq});
    // CHECK-NEXT: shortreal 11 11 00 11 11
    $write("\nshortreal");
    sr = -3.0;
    `SHOW(sr, q)
    `SHOW(sr, f)
    `SHOW(sr, uq)
    `SHOW(sr, reals)
    `SHOW(sr, shorts)
    // CHECK-NEXT: unknown 11 00 11 00
    $write("\nunknown");
    r = -4.0;
    `SHOW(r, x)
    r = 12.0;
    `SHOW(r, x)
    r = 8.0;
    `SHOW(r, ux)
    r = 12.0;
    `SHOW(r, ux)
    // CHECK-NEXT: values 1 0 1 0
    r = -3.0;
    $display("\nvalues %b %b %b %b", r inside {n, u}, r inside {u},
             r inside {[n:0]}, r inside {[u:u]});
    // CHECK-NEXT: real elements 11 00
    $write("real elements");
    `SHOW(n, reals)
    `SHOW(u, reals)
    $display("");
  end
endmodule
