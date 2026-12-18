// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s

// IEEE 1800-2023 6.17 and 7.2.2: a large static array gets its events and
// string member defaults from a loop over its declared range. Each event is
// its own object, in descending and offset ranges, multidimensional arrays,
// struct members and unions, and every string member starts as its default.

typedef struct { int k; event e[4]; event n = null; string s = "dflt"; } item_t;
typedef union { event e; int x; } u_t;

module top;
  event big[99:0];
  event up[5:300];
  event m[20][10];
  item_t items[30];
  u_t us[100];
  struct { int a; item_t inner[2]; } deep[40];
  int hits;
  initial begin
    // CHECK: 0 0 0 0
    $display("%0d %0d %0d %0d", big[0] == big[99], big[3] == big[4],
             up[5] == up[300], m[0][0] == m[19][9]);
    // CHECK-NEXT: 0 1 0 dflt dflt
    $display("%0d %0d %0d %s %s", items[0].e[0] == items[29].e[3],
             items[1].n == null, items[1].e[2] == null, items[29].s,
             deep[39].inner[1].s);
    // CHECK-NEXT: 0 0 1
    $display("%0d %0d %0d", us[0].e == us[99].e,
             deep[0].inner[1].e[3] == deep[39].inner[0].e[0],
             deep[7].inner[1].n == null);
    #1 -> big[0]; -> up[300]; -> m[19][9]; -> items[29].e[3]; -> us[99].e;
    -> deep[39].inner[1].e[3];
    // CHECK-NEXT: hits 63
    #1 $display("hits %0d", hits);
  end
  initial begin @(big[0]); hits += 1; end
  initial begin @(big[99]); hits += 100; end
  initial begin @(up[300]); hits += 2; end
  initial begin @(up[5]); hits += 100; end
  initial begin @(m[19][9]); hits += 4; end
  initial begin @(m[0][0]); hits += 100; end
  initial begin @(items[29].e[3]); hits += 8; end
  initial begin @(items[0].e[3]); hits += 100; end
  initial begin @(us[99].e); hits += 16; end
  initial begin @(us[98].e); hits += 100; end
  initial begin @(deep[39].inner[1].e[3]); hits += 32; end
  initial begin @(deep[39].inner[0].e[3]); hits += 100; end
endmodule
