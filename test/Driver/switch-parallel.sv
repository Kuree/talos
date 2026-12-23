// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Several switches may join the same two nets, of any kind and in any order,
// and switches of an array may share their terminals and their control. The
// strongest of the values that they pass counts (IEEE 1800-2023 28.3.6, 28.8,
// 28.12.1, 28.14).

module top;
  logic on = 0;
  wire a, b, c, d, e, f, g, h;
  wire [1:0] p, q, r;
  assign a = 1'b1;
  assign c = 1'b1;
  assign (weak0, weak1) d = 1'b0;
  assign e = 1'b1;
  assign g = 1'b1;
  assign p = 2'b10;

  tranif0 always1(a, b, on);
  tran always2(b, a);
  rtranif1 mixed1(e, f, on);
  tran mixed2(e, f);
  tranif1 shared[1:0](c, d, on);
  nmos crossed[1:0]({g, h}, {h, g}, on);
  tranif1 swapped[1:0]({p[1], q[0]}, {q[1], p[0]}, on);
  rtranif0 weaker[1:0](q, p, on);
  nmos #(2) delayed[1:0](r[0], p[1], on);

  task show;
    #1 $display("%v %v %v %v %v %v %v", b, f, d, h, q[1], q[0], r[0]);
  endtask

  initial begin
    // CHECK: St1 St1 We0 HiZ Pu1 Pu0 HiZ
    show;
    #4;
    on = 1;
    // CHECK-NEXT: St1 St1 St1 St1 St1 St0 HiZ
    show;
    // CHECK-NEXT: St1 St1 St1 St1 St1 St0 St1
    #2 show;
    on = 0;
    #4;
    // CHECK-NEXT: St1 St1 We0 HiZ Pu1 Pu0 HiZ
    show;
    $finish(0);
  end
endmodule
