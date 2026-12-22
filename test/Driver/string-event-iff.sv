// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An event expression may be a string with an iff condition (IEEE 1800-2023
// 9.4.2, 9.4.2.3). The event is a change from the latest value, also where the
// condition was false for earlier changes, with the condition true at that
// moment.
class box;
  string name = "i";
  bit on;
endclass

module top;
  string s = "a", array[2];
  bit en, clk;
  box b = new;
  always @(s iff en) $display("%0t s=%s", $time, s);
  always @({s, "!"} iff en) $display("%0t cat=%s", $time, s);
  always @(b.name iff b.on) $display("%0t name=%s", $time, b.name);
  always @(array[1] iff en or posedge clk) $display("%0t list", $time);
  // CHECK-NOT: {{^[12] }}
  // CHECK-DAG: 3 s=c
  // CHECK-DAG: 3 cat=c
  // CHECK-DAG: 5 s=c
  // CHECK-DAG: 5 cat=c
  // CHECK-DAG: 6 s=d
  // CHECK-DAG: 6 cat=d
  // CHECK: 7 list
  // CHECK-NEXT: 8 name=k
  // CHECK-NEXT: 10 name=z
  // CHECK-NEXT: 11 list
  // CHECK-NEXT: end
  initial begin
    #1 s = "b"; array[1] = "b";
    // The wait started from "a", and this is a change from "b".
    #1 s = "a";
    en = 1;
    #1 s = "c";
    #1 s = "c"; en = 0; s = "d";
    #1 en = 1; s = "c";
    #1 s = "d"; en = 0;
    #1 clk = 1;
    #1 b.on = 1; b.name = "k";
    #1 b = new;
    #1 b.on = 1; b.name = "z";
    #1 array[0] = "p"; en = 1; array[1] = "p";
    #1 $display("end");
    $finish(0);
  end
endmodule
