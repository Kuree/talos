// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR

// A recursive static function overwrites its shared formal argument, so an
// index calling it is dynamic while an indexed part-select width remains an
// elaborated constant that never runs (IEEE 1800-2023 11.5.1, 13.4.2, 13.4.3).
// Short-circuit operators in an observable constant index keep their
// evaluation order (11.3.5), and automatic recursion with parameters stays
// constant (11.2.1, 11.5.3).
module top;
  localparam int P = 1;
  bit [1:0] v = 2'b10;
  bit [3:0] w = 4'b0110, d;
  bit [1:0] part;
  bit a, b, y;
  int hits;

  function int rec_static(int n);
    if (n) void'(rec_static(0));
    return n;
  endfunction
  function automatic int width_fn(int n);
    $write("NO_WIDTH");
    return n;
  endfunction
  function automatic int mark(int n, string tag);
    $write("%s", tag);
    return n;
  endfunction
  function automatic int rec_auto(int n);
    return n ? rec_auto(n - 1) + P : 0;
  endfunction

  always_comb begin
    y = d[rec_auto(2)];
    hits++;
  end

  initial begin
    // CHECK: 1 0 0
    $display("%0d %0d %b", $bits(v[0 +: rec_static(1)]), rec_static(1),
             v[rec_static(1)]);
    part = w[1 +: width_fn(2)];
    // CHECK-NEXT: part 11
    $display("part %b", part);
    a = w[(0 && mark(1, "NO")) + 1];
    b = w[(1 && mark(1, "YES")) + 1];
    // CHECK-NEXT: {{^}}YES sc 1 1
    $display(" sc %b %b", a, b);
    #1 $display("auto %b %0d", y, hits);
    d[0] = 1;
    #1 $display("auto %b %0d", y, hits);
    d[2] = 1;
    #1 $display("auto %b %0d", y, hits);
    // CHECK-NEXT: auto 0 1
    // FOUR-NEXT: auto 0 1
    // FOUR-NEXT: auto 1 2
    // TWO-NEXT: auto 0 2
    // TWO-NEXT: auto 1 3
  end
endmodule
