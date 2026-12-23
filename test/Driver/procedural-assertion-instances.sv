// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A procedural concurrent assertion takes its clock from its procedure and is
// attempted each time the procedure reaches it, once in an initial procedure,
// in every instance of a module (IEEE 1800-2023 16.14.6, 16.14.6.1).
module leaf (
    input logic clock
);
  int always_count, initial_count, last_count, skipped;
  logic one = 1;
  bit enable = 1;
  default clocking @(posedge clock);
  endclocking

  always @(posedge clock) begin
    if (enable) begin
      assert property (one) always_count++;
    end else
      skipped++;
  end
  initial assert property (@(posedge clock) one) initial_count++;
  initial begin
    #12 last : assert property (one) last_count++;
  end
endmodule

module plain (
    input logic clock
);
  int count;
  logic one = 1;
  always @(posedge clock) begin
    assert property (one) count++;
  end
endmodule

module wrapper (
    input logic clock
);
  plain inner (clock);
endmodule

module top;
  logic clock = 0;
  leaf a (clock), b (clock);
  plain c (clock), d (clock);
  wrapper e (clock), f (clock);
  always #5 clock = ~clock;
  initial begin
    #1 b.enable = 0;
    #51;
    // CHECK: a 5 1 1 0
    $display("a %0d %0d %0d %0d", a.always_count, a.initial_count, a.last_count,
             a.skipped);
    // CHECK-NEXT: b 0 1 1 5
    $display("b %0d %0d %0d %0d", b.always_count, b.initial_count, b.last_count,
             b.skipped);
    // CHECK-NEXT: 5 5 5 5
    $display("%0d %0d %0d %0d", c.count, d.count, e.inner.count, f.inner.count);
    $finish(0);
  end
endmodule
