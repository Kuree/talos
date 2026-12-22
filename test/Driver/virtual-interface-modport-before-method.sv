// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A modport may import a task or function that the interface declares after it,
// and calls through a virtual interface, with or without the modport, and
// through a port reach it (IEEE 1800-2023 25.7, 25.9).
interface chan(input bit clk);
  modport drv(import put, import get, input clk);
  modport mon(import get);
  int last;
  task put(int k);
    @(posedge clk) last = k;
    $display("%m %0d", k);
  endtask
  function int get(int k);
    return last + k;
  endfunction
endinterface
module user(chan.drv c);
  initial begin
    #1 c.put(9);
    $display("%0d", c.get(1));
  end
endmodule
class agent;
  virtual chan.drv d;
  virtual chan.mon m;
  task run();
    d.put(4);
    $display("%0d %0d", m.get(10), d.get(20));
  endtask
endclass
module top;
  bit clk;
  chan a(clk), b(clk), u(clk);
  user inst(u);
  virtual chan v = a;
  agent g = new;
  always #5 clk = !clk;
  initial begin
    // CHECK: top.u.put 9
    // CHECK-NEXT: 10
    #6;
    // CHECK-NEXT: top.a.put 3
    // CHECK-NEXT: 4
    v.put(3);
    $display("%0d", v.get(1));
    v = b;
    // CHECK-NEXT: top.b.put 7
    // CHECK-NEXT: 3 7
    v.put(7);
    $display("%0d %0d", a.get(0), v.get(0));
    g.d = a;
    g.m = b;
    // CHECK-NEXT: top.a.put 4
    // CHECK-NEXT: 17 24
    g.run();
    // CHECK-NEXT: top.b.put 1
    fork v.put(1); join
    // CHECK-NEXT: 1
    $display("%0d", b.last);
    $finish(0);
  end
endmodule
