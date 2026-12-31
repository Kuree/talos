// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 7.4.6, 11.4.5:
// 1. Sixteen 5-int structs (80 scalar members) compare inline without a loop.
// 2. Small padded 1- and 2-element arrays ignore padding bits in case and
//    logical equality in both native and bytecode tiers.
// 3. 256-int arrays compare accurately when only the last element differs.
//
// SIM: simulation.func private @{{.*}}eq_big
// SIM-NOT: simulation.ref.array_element
// SIM-NOT: cf.cond_br
// SIM: simulation.return
module top;
  typedef struct { int x, y, z, t, u; } big_t;

  big_t sa[16], sb[16];
  bit [2:0] b1a[1], b1b[1], b2a[2], b2b[2];
  logic [4:0] l1a[1], l1b[1], l2a[2], l2b[2];
  int ia[256], ib[256];

  function automatic bit eq_big(ref big_t x[16], ref big_t y[16]);
    return x === y;
  endfunction

  initial begin
    foreach (sa[i]) begin
      sa[i] = '{i, i + 1, i + 2, i + 3, i + 4};
      sb[i] = '{i, i + 1, i + 2, i + 3, i + 4};
    end
    // CHECK: big 1 0
    $write("big %0d ", eq_big(sa, sb));
    sb[15].u = 999;
    $display("%0d", eq_big(sa, sb));

    b1a[0] = 3'd5; b1b[0] = 3'd5;
    b2a[0] = 3'd2; b2b[0] = 3'd2; b2a[1] = 3'd6; b2b[1] = 3'd6;
    // CHECK-NEXT: pad2 1 1 0
    $write("pad2 %0d %0d ", b1a === b1b, b2a === b2b);
    b2b[1] = 3'd7;
    $display("%0d", b2a === b2b);

    l1a[0] = 5'b10101; l1b[0] = 5'b10101;
    l2a[0] = 5'b01010; l2b[0] = 5'b01010;
    l2a[1] = 5'b11x00; l2b[1] = 5'b11x00;
    // CHECK-NEXT: pad4 1 x 1 0
    $write("pad4 %b %b %b ", l1a == l1b, l2a == l2b, l2a === l2b);
    l2b[1] = 5'b11z00;
    $display("%b", l2a === l2b);

    ia[255] = 41; ib[255] = 42;
    // CHECK-NEXT: last 1 0 1
    $write("last %0d %0d ", ia !== ib, ia === ib);
    ib[255] = 41;
    $display("%0d", ia === ib);
  end
endmodule
