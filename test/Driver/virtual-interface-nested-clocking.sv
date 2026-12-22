// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A virtual interface reaches the clocking block of an instance nested in the
// interface, of an element of an array of instances too (IEEE 1800-2023 14.8,
// 14.13, 14.16, 25.9): its event, its inputs, and its outputs, with the clock
// of the nested instance.
interface leaf(input bit clk);
  logic [3:0] d = 0, q = 0;
  wire [3:0] w;
  logic en = 1;
  clocking cb @(posedge clk iff en);
    input d; output q; output negedge w;
  endclocking
  clocking cn @(posedge clk);
    input negedge d; output q;
  endclocking
endinterface

interface mid(input bit clk);
  leaf l(clk);
  leaf array[2](clk);
endinterface

class driver;
  virtual mid v;
  task run;
    @(v.l.cn) $display("%0t cn %h", $time, v.l.cn.d);
    v.l.cn.q <= 7;
    @(v.array[1].cb) $display("%0t cb %h", $time, v.array[1].cb.d);
    v.array[1].cb.w <= 9;
    v.l.cb.q <= 2;
    @(v.l.cb) $display("%0t cb %h", $time, v.l.cb.d);
  endtask
endclass

module top;
  bit clk;
  mid a(clk), b(clk);
  driver r = new;
  always #5 clk = ~clk;
  always @(b.l.q) $display("%0t q %h", $time, b.l.q);
  always @(b.array[1].w) $display("%0t w %h", $time, b.array[1].w);
  always @(a.l.q) $display("wrong instance");
  initial begin
    #1 b.l.d = 3; b.array[1].d = 6;
    #20 b.l.d = 4;
  end
  // CHECK: 5 cn x
  // CHECK-NEXT: 5 q 7
  // CHECK-NEXT: 15 cb 6
  // CHECK-NEXT: 15 q 2
  // CHECK-NEXT: 20 w 9
  // CHECK-NEXT: 25 cb 4
  // CHECK-NOT: {{.}}
  initial begin
    r.v = b;
    r.run();
    $finish(0);
  end
endmodule
