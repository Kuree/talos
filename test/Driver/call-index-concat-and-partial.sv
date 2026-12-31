// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s --check-prefix=FOUR

// Discarded concatenation operands still contribute the sensitivity of calls
// inside them, expression operands keep precise sensitivity, partial constant
// ranges wait only for the in-range bits, and two-state constant index calls
// keep their elaborated prefix (IEEE 1800-2023 9.2.2.2.1, 11.3.5, 11.5.1,
// 11.5.3).
`timescale 1ns/1ns
module top;
  function automatic int ix_quiet(int n);
    $write("");
    return n;
  endfunction
  function automatic int ix_mark(int n);
    $write("F");
    return n;
  endfunction
  function automatic int ix_div(int n);
    return 4 / n;
  endfunction

  // Calls inside discarded concatenation operands keep sensitivity.
  bit lo1, flag1, y1, seen1;
  function automatic bit sample_body();
    seen1 = flag1;
    return flag1;
  endfunction
  always_comb y1 = {sample_body(), lo1}[ix_quiet(0)];

  bit hi2, lo2, flag2, y2, seen2;
  function automatic bit sample_arg(bit x);
    seen2 = x;
    return x;
  endfunction
  always_comb y2 = {hi2 ^ sample_arg(flag2), lo2}[ix_quiet(0)];

  // Expression operand in concatenation ignores discarded hi.
  bit hi3, lo3, y3;
  always_comb y3 = {hi3, ~lo3}[ix_mark(0)];

  // Partial constant range waits only for the overlapping bit.
  bit [3:0] vp;
  bit [1:0] yp;
  always_comb yp = vp[ix_mark(3) +: 2];

  // Two-state constant division index keeps disjoint write prefix.
  bit [3:0] vd;
  int hits_d;
  bit en = 1;
  always_comb begin
    hits_d++;
    if (en) vd[ix_div(2)] = vd[0];
  end

  initial begin
    #1 $display(" init %b%b %b%b %b %h %b%0d",
                seen1, y1, seen2, y2, y3, yp, vd[2], hits_d);
    flag1 = 1; flag2 = 1; hi2 = 1; hi3 = 1; vp[0] = 1; vd[0] = 1;
    #1 $display(" mid %b%b %b%b %b %h %b%0d",
                seen1, y1, seen2, y2, y3, yp, vd[2], hits_d);
    lo1 = 1; lo2 = 1; lo3 = 1; vp[3] = 1; vd[0] = 0;
    #1 $display(" end %b%b %b%b %b %h %b%0d",
                seen1, y1, seen2, y2, y3, yp, vd[2], hits_d);
    // FOUR: {{^}}FF init 00 00 1 0 01
    // FOUR-NEXT: {{^}} mid 10 10 1 0 12
    // FOUR-NEXT: {{^}}FF end 11 11 0 1 03
    // Under --two-state, index calls evaluate at run time without four-state
    // elaboration folds; values and non-self-triggering writes stay exact.
    // TWO: {{^}}FF init 00 00 1 0 01
    // TWO-NEXT: {{^}}FF mid 10 10 1 0 12
    // TWO-NEXT: {{^}}FF end 11 11 0 1 03
  end
endmodule
