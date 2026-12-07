// RUN: talos -O1 %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 20.7 (lrm-2023.txt:41455-41457, 41512-41526).
// A selector can name an integral associative dimension or the packed
// dimension of its elements. Empty associative extrema and invalid
// selectors yield X.
// CHECK: allocated=-2:9 size=2
// CHECK-NEXT: bounds=0:2147483647 increment=-1
// CHECK-NEXT: default-high=9 right=2147483647
// CHECK-NEXT: literal-right=2147483647 literal-size=8
// CHECK-NEXT: typed-right=255:127:-1:2147483647
// CHECK-NEXT: four-state=1:1
// CHECK-NEXT: packed=0:7 size=8
// CHECK-NEXT: invalid=1
// CHECK-NEXT: empty=1:1 size=0

module top;
  bit [7:0] a[int];
  byte u[bit [7:0]];
  byte s[byte];
  byte wide[longint];
  byte four_state[integer];
  int selector = 1;
  integer lo, hi;
  initial begin
    a[-2] = 1;
    a[9] = 2;
    lo = $low(a, selector);
    hi = $high(a, selector);
    $display("allocated=%0d:%0d size=%0d", lo, hi, $size(a, selector));
    $display("bounds=%0d:%0d increment=%0d", $left(a, selector),
             $right(a, selector), $increment(a, selector));
    $display("default-high=%0d right=%0d", $high(a), $right(a));
    $display("literal-right=%0d literal-size=%0d", $right(a, 1), $size(a, 2));
    // The largest longint key has all 32 low bits set. The integer return
    // type truncates it and prints -1 (lrm-2023.txt:41455, 41520).
    $display("typed-right=%0d:%0d:%0d:%0d", $right(u, 1), $right(s, 1),
             $right(wide, 1), $right(four_state, 1));
    $display("four-state=%0d:%0d", $low(four_state, 1) === 'x,
             $high(four_state, 1) === 'x);
    selector = 2;
    $display("packed=%0d:%0d size=%0d", $low(a, selector),
             $high(a, selector), $size(a, selector));
    selector = 3;
    lo = $low(a, selector);
    $display("invalid=%0d", lo === 'x);
    a.delete();
    selector = 1;
    lo = $low(a, selector);
    hi = $high(a, selector);
    $display("empty=%0d:%0d size=%0d", lo === 'x, hi === 'x, $size(a));
    $finish;
  end
endmodule
