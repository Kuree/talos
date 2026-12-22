// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 --vpi=full %s -o %t/native
// RUN: %t/native | FileCheck %s

// With full VPI access a virtual interface may select an interface that
// contains interface instances, and call their functions and tasks (IEEE
// 1800-2023 25.9).
interface leaf;
  logic q = 0;
  task go(logic k);
    #1 q = k;
    $display("%m %b", q);
  endtask
endinterface
interface sub(input bit clk);
  logic [3:0] a = 1;
  leaf l();
  function int twice(int k);
    return 2 * k + a;
  endfunction
  modport mp(input a, import twice);
endinterface
interface mid(input bit clk);
  sub s1(clk);
  sub s2(clk);
endinterface
module top;
  bit clk;
  mid a(clk), b(clk);
  virtual mid vm = a;
  virtual sub vs = b.s2;
  virtual sub.mp vp = b.s1;
  initial begin
    b.s1.a = 5;
    b.s2.a = 6;
    // CHECK: 1 9 3
    $display("%0d %0d %0d", vm.s1.a, vm.s1.twice(4), vm.s2.twice(1));
    vm = b;
    // CHECK-NEXT: 5 13 14 5
    $display("%0d %0d %0d %0d", vm.s1.a, vm.s1.twice(4), vs.twice(4),
             vp.twice(0));
    // CHECK-NEXT: top.b.s2.l.go 1
    vm.s2.l.go(1);
    // CHECK-NEXT: 0 1 0
    $display("%b %b %b", b.s1.l.q, b.s2.l.q, a.s2.l.q);
    $finish(0);
  end
endmodule
