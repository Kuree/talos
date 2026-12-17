// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// Before the first clock tick a sampled value function uses the default
// sampled value: the value assigned in the declaration (IEEE 1800-2023
// 16.5.1, 16.9.3). Writing an element of a dynamic array, queue or
// associative array before then does not change it.

module top;
  typedef struct { int q[$]; } holder_t;
  int d[] = '{1, 2};
  int q[$] = '{0};
  int a[int] = '{1: 5};
  holder_t h = '{q: '{4}};
  int n[] = new[2];
  bit clk;
  always #5 clk = ~clk;
  initial begin
    #3 d[1] = 8; q[0] = 3; a[1] = 6; h.q[0] = 9; n[0] = 7;
    #20 $finish;
  end

  always @(posedge clk)
    if ($time == 5)
      $display("first d=%0d q=%0d a=%0d h=%0d n=%0d", $past(d[1]), $past(q[0]),
               $past(a[1]), $past(h.q[0]), $past(n[0]));

  past_d: assert property (@(posedge clk) $past(d[1]) == 2)
    $display("%0t pass d", $time); else $display("%0t fail d", $time);
  past_q: assert property (@(posedge clk) $past(q[0]) == 0)
    $display("%0t pass q", $time); else $display("%0t fail q", $time);
  past_a: assert property (@(posedge clk) $past(a[1]) == 5)
    $display("%0t pass a", $time); else $display("%0t fail a", $time);
  past_h: assert property (@(posedge clk) $past(h.q[0]) == 4)
    $display("%0t pass h", $time); else $display("%0t fail h", $time);
  rose_q: assert property (@(posedge clk) $rose(q[0] > 2))
    $display("%0t pass rose", $time); else $display("%0t fail rose", $time);
  stable_d: assert property (@(posedge clk) $stable(d[1]))
    $display("%0t pass stable", $time); else $display("%0t fail stable", $time);
endmodule

// CHECK-DAG: first d=2 q=0 a=5 h=4 n=0
// CHECK-DAG: 5 pass d
// CHECK-DAG: 5 pass q
// CHECK-DAG: 5 pass a
// CHECK-DAG: 5 pass h
// CHECK-DAG: 5 pass rose
// CHECK-DAG: 5 fail stable
// CHECK-DAG: 15 fail d
// CHECK-DAG: 15 fail q
// CHECK-DAG: 15 fail a
// CHECK-DAG: 15 fail h
// CHECK-DAG: 15 fail rose
// CHECK-DAG: 15 pass stable
