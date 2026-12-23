// RUN: talos --top=top -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --top=top -O3 --vpi=read %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --top=top -O3 --vpi=full %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A port of an array type that is the variable it connects to (IEEE 1800-2023
// 4.7, 23.3.3.2) shows each change as an event, once, and to the sampled
// values and the assertions of the module in the same region as a copy does.

module events(input var int q[$], input bit clk);
  int sizes, combs, firsts;
  always @(q.size()) sizes++;
  always @(q[0]) firsts++;
  always_comb begin
    combs++;
    foreach (q[i]) if (q[i] == 99) $display("99 is there at %0t", $time);
  end
  initial begin
    wait (q.size() == 3) $display("three at %0t", $time);
    @(q.size()) $display("next size %0d at %0t", q.size(), $time);
  end
  // The clock of time 5 rises in the step that makes the size 3.
  grows: assert property (@(posedge clk) q.size() != 3)
    else $display("size 3 sampled at %0t, now %0d", $time, q.size());
  observed: assert #0 (q.size() != 4)
    else $display("size 4 at %0t", $time);
  final $display("sizes %0d firsts %0d", sizes, firsts);
endmodule

module drives(output var int o[$]);
  initial begin
    o = '{4};
    #1 o <= '{5};
    #1 o = '{6, 7};
    o.push_back(8);
  end
endmodule

module passes(output var int o[$], input int unused[$]);
  drives u(o);
endmodule

module associative(input var int a[string], input var int d[]);
  int n;
  always_comb begin
    n = d.sum();
    foreach (a[k]) n += a[k];
  end
  always @(n) $display("n %0d at %0t", n, $time);
endmodule

module top;
  int q[$], o[$], a[string], d[];
  bit clk;
  events u_events(q, clk);
  passes u_passes(o, q);
  associative u_associative(a, d);

  initial begin
    #1 q = '{1, 2};
    #1 q[0] = 99;
    #1 q[0] = 1;
    #2 clk = 1;
    q.push_back(3);
    #5 clk = 0;
    #5 clk = 1;
    q.push_back(4);
    #5 q = '{7};
    #5 $finish(0);
  end
  initial begin
    #1 a["x"] = 1;
    #1 d = '{10, 20};
    #1 a["y"] = 2;
    a.delete("x");
    #1 d[1] = 5;
  end
  initial begin
    #0.5;
    $display("zero %p", o);
    #1 $display("one %p", o);
    #1 $display("two %p", o);
  end

  // CHECK-DAG: zero '{4}
  // CHECK-DAG: one '{5}
  // CHECK-DAG: two '{6, 7, 8}
  // CHECK-DAG: n 1 at 1
  // CHECK-DAG: n 31 at 2
  // CHECK-DAG: n 32 at 3
  // CHECK-DAG: n 17 at 4
  // CHECK-DAG: 99 is there at 2
  // CHECK-DAG: three at 5
  // CHECK-DAG: next size 4 at 15
  // CHECK-DAG: size 3 sampled at 15, now 4
  // CHECK-DAG: size 4 at 15
  // CHECK: sizes 4 firsts 4
endmodule
