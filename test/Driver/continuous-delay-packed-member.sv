// The delay of a continuous assignment holds also for a member or element with
// no string of a variable that holds one (IEEE 1800-2023 10.3.3).
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

typedef struct { string s; int n; } item;

module top;
  item v, w, a[2];
  int x = 1, y;
  assign #3 v.n = x;
  assign #3 {w.n, y} = {x + 32'd1, x + 32'd2};
  assign #3 a[1].n = x + 3;
  always @(v.n) $display("%0t v %0d", $time, v.n);
  initial begin
    #2 $display("%0t %0d %0d %0d %0d", $time, v.n, w.n, y, a[1].n);
    #2 $display("%0t %0d %0d %0d %0d", $time, v.n, w.n, y, a[1].n);
    #6 x = 5; v.s = "kept";
    #1 x = 2;
    #4 $display("%0t %p %0d %0d %p", $time, v, w.n, y, a);
    $finish(0);
  end
  // CHECK: 2 0 0 0 0
  // CHECK-NEXT: 3 v 1
  // CHECK-NEXT: 4 1 2 3 4
  // CHECK-NEXT: 14 v 2
  // CHECK-NEXT: 15 '{s:"kept", n:2} 3 4 '{'{s:"", n:0}, '{s:"", n:5}}
endmodule
