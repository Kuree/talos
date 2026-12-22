// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// $monitor displays its list again when any argument changes (IEEE 1800-2023
// 21.2.3). A string, a container or an unpacked structure in the list is
// watched like any other argument, and does not stop the others from being
// watched. A step in which no argument changes displays nothing.
module top;
  class C;
    int n = 0;
    string s = "p";
    function int num(); return n; endfunction
    function string str(); return s; endfunction
  endclass
  typedef struct { int a; string s; } pair_t;
  C c = new;
  string s = "a";
  int q[$];
  pair_t p = '{0, "i"};
  int unused = 0;
  initial $monitor("%0t %s %0d %s %p %p", $time, s, c.num(), c.str(), q, p);
  initial begin
    // CHECK: 0 a 0 p '{} '{a:0, s:"i"}
    #1 c.n = 1;
    // CHECK-NEXT: 1 a 1 p '{} '{a:0, s:"i"}
    #1 s = "b";
    // CHECK-NEXT: 2 b 1 p '{} '{a:0, s:"i"}
    #1 unused = 1;
    #1 c.s = "r";
    // CHECK-NEXT: 4 b 1 r '{} '{a:0, s:"i"}
    #1 q.push_back(3);
    // CHECK-NEXT: 5 b 1 r '{3} '{a:0, s:"i"}
    #1 q[0] = 4;
    // CHECK-NEXT: 6 b 1 r '{4} '{a:0, s:"i"}
    #1 s = "b";
    #1 p.s = "j";
    // CHECK-NEXT: 8 b 1 r '{4} '{a:0, s:"j"}
    #1 p.a = 5;
    // CHECK-NEXT: 9 b 1 r '{4} '{a:5, s:"j"}
    #1 c = new;
    // CHECK-NEXT: 10 b 0 p '{4} '{a:5, s:"j"}
    #1 s = "";
    // CHECK-NEXT: 11 {{ *}}0 p '{4} '{a:5, s:"j"}
    #1 q.delete();
    // CHECK-NEXT: 12 {{ *}}0 p '{} '{a:5, s:"j"}
    // CHECK-NOT: {{.}}
    #1 $finish(0);
  end
endmodule
