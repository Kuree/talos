// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The sampled value of an array or structure includes its strings and the
// members of its unions. The blocking assignments of the clock's time step are
// not part of it (IEEE 1800-2023 16.5.1).
module top;
  typedef struct { int x; string s; } S;
  typedef union { int i; shortreal r; } U;
  bit c;
  S rows[2][9], a[9], b[9];
  string sa[2], sb[2];
  U ua[9], ub[9];
  function automatic int get(input U u[9]);
    return u[8].i;
  endfunction
  initial begin
    #1 rows[0][8] = '{1, "A"};
    rows[1][8] = '{1, "B"};
    a[8].s = "kit";
    b = a;
    sa[1] = "kit";
    sb = sa;
    ua[8].i = 7;
    ub = ua;
    #1 rows[1][8] = '{2, "A"};
    a[8].s = "fox";
    sa[1] = "fox";
    ua[8].i = 8;
    c = 1;
    #1 $finish(0);
  end
  row: assert property (@(posedge c) rows[0] != rows[1])
    $display("row P"); else $display("row F");
  whole: assert property (@(posedge c) a == b)
    $display("whole P"); else $display("whole F");
  strings: assert property (@(posedge c) sa == sb)
    $display("strings P"); else $display("strings F");
  unions: assert property (@(posedge c) ua == ub && get(ua) == 7)
    $display("unions P"); else $display("unions F");
endmodule

// CHECK-DAG: row P
// CHECK-DAG: whole P
// CHECK-DAG: strings P
// CHECK-DAG: unions P
