// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=FOUR
// RUN: talos -O0 --two-state %s -o %t.t0 && %t.t0 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state %s -o %t.t3 && %t.t3 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.tbc && %t.tbc | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --debug-check-wakeups %s -o %t.tdbg && %t.tdbg | FileCheck %s --check-prefix=TWO

// Under --two-state, constant select indices whose functions read no design
// variable or retained static state keep their elaborated value for both the
// selected bit and the longest static prefix (IEEE 1800-2023 11.2.1, 11.5.3,
// 13.4.3). Standalone calls and dynamic variable-index calls evaluate in two
// states at run time.
module top;
  localparam logic LPX = 1'bx;

  function int ix_lit(int n);
    if (1'bx === 1'b0) ix_lit = n;
    else ix_lit = 0;
  endfunction

  function automatic int ix_lit_comb(int n);
    if (1'bx === 1'b0) return n;
    return 0;
  endfunction

  function automatic int ix_uninit(int n);
    logic u;
    if (u === 1'b0) return n;
    return 0;
  endfunction

  function automatic int ix_param(int n);
    if (LPX === 1'b0) return n;
    return 0;
  endfunction

  function automatic int ix_init(int n);
    logic u = 1'b1;
    return u ? n : 0;
  endfunction

  bit [1:0] data = 2'b10;
  bit [1:0] v1, v2, v3;
  int k = 1;
  bit y1, y2, y3;

  always_comb y1 = v1[ix_lit_comb(1)];
  always_comb y2 = v2[ix_uninit(1)];
  always_comb y3 = v3[ix_init(0) + (1'bx === 1'b0)];

  initial begin
    #1 $display("vals %0d %b %b / %0d %b / %0d %b / %b %b",
                ix_lit(1), data[ix_lit(1)], data[ix_lit(k)],
                ix_uninit(1), data[ix_uninit(1)],
                ix_param(1), data[ix_param(1)],
                data[ix_init(1)], data[ix_init(1'bx === 1'b0)]);
    v1[1] = 1;
    v2[1] = 1;
    v3[1] = 1;
    #1 $display("comb %b %b %b", y1, y2, y3);
  end
  // FOUR: vals 0 0 0 / 0 0 / 0 0 / 1 0
  // FOUR-NEXT: comb 0 0 0
  // TWO: vals 1 0 1 / 1 0 / 1 0 / 1 0
  // TWO-NEXT: comb 0 0 0
endmodule
