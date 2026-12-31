// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s --check-prefix=TWO

// X and Z both read as zero through b (6.11.2, 7.3.1). The pulse
// exposes an extra activation even if the final value is unchanged.
// CHECK: 4 2 2 2 8
// TWO: 4 2 2 2 4
module top;
  typedef union packed { bit b; logic l; } U;
  U a[2];
  wire U n = a[1];
  bit armed, p, q, r;
  int changes, direct, via_call, via_net, raw;
  function automatic bit read_bit();
    return a[1].b;
  endfunction
  always @(a[1].b) if (armed) changes++;
  always @(a[1].l) if (armed) raw++;
  always_comb begin
    p = 0;
    if (!a[1].b) p = 1;
  end
  always_comb begin
    q = 0;
    if (!read_bit()) q = 1;
  end
  always_comb begin
    r = 0;
    if (!n.b) r = 1;
  end
  always @(posedge p) if (armed) direct++;
  always @(posedge q) if (armed) via_call++;
  always @(posedge r) if (armed) via_net++;
  initial begin
    #1 a[1].l = 0;
    #1 armed = 1;
    #1 a[1].l <= 1'bx;
    #1 a[1].l <= 1'bz;
    #1 a[1].l <= 1;
    #1 a[1].l <= 1'bx;
    #1 a[1].l <= 1'bz;
    #1 a[1].l <= 0;
    #1 a[1].l <= 1;
    #1 a[1].l <= 0;
    #1 $display("%0d %0d %0d %0d %0d", changes, direct, via_call, via_net, raw);
    $finish(0);
  end
endmodule
