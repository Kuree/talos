// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Both modules have the same processes, and the initialization RNG of every
// instance starts from the default seed, so both draw the same values (IEEE
// 1800-2023 18.14.1). The compiler starts further processes for the sampled
// values, the clocking event, the sequence and the timing check of `helped`;
// they take no seed from it.
module plain(input bit clk);
  int first, tick, last;
  initial first = $urandom;
  always @(posedge clk) tick = $urandom;
  initial #1 last = $urandom;
endmodule

module helped(input bit clk);
  int first, tick, last, n;
  clocking cb @(posedge clk iff n[0]); input n; endclocking
  sequence s; @(posedge clk) n[0]; endsequence
  reg notifier;
  specify $setup(clk, posedge clk, 1, notifier); endspecify
  initial first = $urandom;
  always @(posedge clk) begin
    tick = $urandom;
    n <= $past(n) + $past(first) + s.triggered;
  end
  initial #1 last = $urandom;
endmodule

module top;
  bit clk;
  plain p(clk);
  helped h(clk);
  initial begin
    #3 clk = 1;
    #1 $display("repeated=%b", p.first == p.tick || p.tick == p.last || p.first == p.last);
    $display("equal=%b%b%b", p.first == h.first, p.tick == h.tick, p.last == h.last);
    $finish(0);
  end
endmodule

// CHECK: repeated=0
// CHECK-NEXT: equal=111
