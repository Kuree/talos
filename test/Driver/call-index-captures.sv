// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// An index runs once when captured (14.15, 21.2.1.4). Neither range
// bounds nor indexed widths run or extend the wait (11.5.1, 11.5.3).
`timescale 1ns/1ns
module top;
  function int ix(int x);
    $write("I%0d ", x);
    return x;
  endfunction
  bit clk, high;
  bit [2:0] d;
  wire [1:0] y = {high,d}[ix(1)+:ix(2)];
  wire [1:0] n = 2;
  clocking cb @(posedge clk); input d; endclocking
  typedef struct {int a[2];} holder;
  holder bank[2];
  int hits;
  initial begin
    #1 $display("y=%b",y);
    high=1;
    #1 $display("y=%b",y);
    $display("%v %v",n[ix(1)],n[ix(1):ix(1)]);
    foreach(bank[ix(1)].a[j]) ++hits;
    $display("hits=%0d",hits);
    #1 @(posedge cb.d[ix(1)]) $display("time=%0d",$time);
  end
  initial begin #2 clk=1; #2 clk=0; #1 d[1]=1; #1 clk=1; #2; end
  // CHECK: I1 y=00
  // CHECK-NEXT: y=00
  // CHECK-NEXT: I1 St1 St1
  // CHECK-NEXT: I1 hits=2
  // CHECK-NEXT: I1 I1 time=6
endmodule
