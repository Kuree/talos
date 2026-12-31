// RUN: talos -O3 %s -o %t && not --status=19 %t 2>&1 | FileCheck %s
// RUN: talos -O0 %s -o %t.o0 && not --status=19 %t.o0 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && not --status=19 %t.bc 2>&1 | FileCheck %s

// The condition and the selected arm of ?: are operands of the constraint: an x
// or z in one is an error, and randomize() returns 0 (IEEE 1800-2023 18.3). The
// arm that is not selected is not read, and a guard of the state can rule an
// expression out (18.5.12).
module top;
  typedef struct packed { logic [1:0] a, b; } Pair;
  typedef enum logic [1:0] { A, B, C } Kind;
  logic [1:0] unknown = 'x, zero = 0;
  bit one = 1;
  Pair pair = 'x;
  Kind kind = Kind'('x);
  logic [3:0] part = 4'bx001;
  logic [3:0] fixed[4] = '{1, 2, 'x, 3};
  logic [1:0] dynamic[] = '{1, 'x};
  logic [7:0] big = 8'hx1;
  bit [3:0] r;
  int bad;

`define CHECK(OK, CONSTRAINT) \
  if (std::randomize(r) with { CONSTRAINT; } != OK) begin \
    bad++; \
    $display("line %0d: not %0d", `__LINE__, OK); \
  end

  initial begin
    // The condition.
    `CHECK(0, r == (unknown ? 4'd1 : 4'd2))
    `CHECK(0, (unknown ? 1 : 0) -> r == 1)
    `CHECK(1, (zero && unknown) -> r == 1)
    // The arm, for each kind of type.
    `CHECK(0, r == (one ? part : 4'd2))
    `CHECK(0, r == (one ? pair : 4'd1))
    `CHECK(0, r[1:0] == (one ? kind : B))
    `CHECK(0, r == (one ? fixed[2] : 4'd1))
    `CHECK(1, r == (one ? fixed[1] : 4'd1))
    `CHECK(0, r[1:0] == (one ? dynamic[1] : 2'd1))
    `CHECK(1, r[1:0] == (one ? dynamic[0] : 2'd1))
    `CHECK(0, r == (one ? big[7:4] : 4'd1))
    `CHECK(1, r == (one ? big[3:0] : 4'd1))
    // The other arm.
    `CHECK(1, r == (one ? 4'd2 : part))
    `CHECK(1, r == (!one ? part : 4'd2))
    // Inside of other expressions.
    `CHECK(0, r == (one ? (zero == 0 ? part : 4'd1) : 4'd2))
    `CHECK(0, one -> r == (zero == 0 ? part : 4'd2))
    `CHECK(1, zero != 0 -> r == (one ? part : 4'd2))
    `CHECK(0, r inside {(one ? part : 4'd2)})
    `CHECK(0, r inside {[0 : (one ? part : 4'd2)]})
    `CHECK(0, r == ((one ? part : 4'd2) | 4'd8))
    // CHECK-NOT: not
    // CHECK: bad=0
    $display("bad=%0d", bad);
    $finish(0);
  end
endmodule
