// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O0 --execution-tier=bytecode --two-state %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=TWO

// IEEE 1800-2023 13.4, 13.4.3: an index such as f(1) is a constant expression,
// but only one that has to be constant is evaluated by the elaboration. Each
// evaluation of any other select calls the function, whose output shows, and
// which can count its calls or keep a value.

module top;
  typedef struct { int v; } item_t;
  localparam bit [7:0] P = 8'h02;
  function automatic int f(int n, string s); $write("%s ", s); return n; endfunction
  function int last(int n); if (n != 0) last = n; endfunction
  function automatic int inner(int n);
    int t[3] = '{5, 6, 7};
    return t[f(n, "in")];
  endfunction

  bit [7:0] a, b = 8'h02, c, d;
  int m[4] = '{10, 11, 12, 13}, x;
  item_t s[2];
  wire [7:0] n;
  // CHECK-NOT: target
  assign n[f(1, "target")] = 1;
  always_comb if ($time > 0) d[f(1, "comb")] = d[0] ^ c[f(0, "read")];

  initial begin
    // CHECK: bit 1
    x = b[f(1, "bit")]; $display("%0d", x);
    // CHECK-NEXT: part 1
    x = b[f(0, "part") +: 2] >> 1; $display("%0d", x);
    // CHECK-NEXT: sum 12
    x = m[f(1, "sum") + 1]; $display("%0d", x);
    // CHECK-NEXT: parameter 1
    x = P[f(1, "parameter")]; $display("%0d", x);
    // CHECK-NEXT: write 04
    a[f(2, "write")] = 1; $display("%h", a);
    // CHECK-NEXT: update 00
    a[f(2, "update")] ^= 1; $display("%h", a);
    // CHECK-NEXT: step 02
    a[f(1, "step")]++; $display("%h", a);
    // CHECK-NEXT: row bit 9
    m[f(0, "row")][f(1, "bit")] = 0; m[0]++; $display("%0d", m[0]);
    // CHECK-NEXT: member 3
    s[f(1, "member")].v = 3; $display("%0d", s[1].v);
    // CHECK-NEXT: nested both 11
    x = m[f(f(1, "nested"), "both")]; $display("%0d", x);
    // CHECK-NEXT: in 3
    x = inner(1) - 3; $display("%0d", x);
    // CHECK-NEXT: kept 13 13
    x = m[last(3)]; $write("kept %0d", x); x = m[last(0)]; $display(" %0d", x);
    // CHECK-NEXT: bounds 2
    x = b[f(1, "no") : f(0, "no")]; $display("bounds %0d", x);
    // CHECK-NEXT: later 01
    a = 2; a[f(0, "later")] <= 1; a[1] <= 0; #1 $display("%h", a);
    // The block waits for d[0] and c[0] only in four-state (9.2.2.2.1, 11.5.3).
    // Under --two-state, calls do not use four-state elaboration folds so c[1]
    // also wakes the block without changing the computed values.
    // FOUR-NEXT: read comb 1: read comb 2: done
    // TWO-NEXT: read comb 1: read comb 2: read comb done
    c = 1; #1 $write("1: "); d[0] = 1; #1 $write("2: "); c[1] = 1; #1 $display("done");
  end
endmodule
