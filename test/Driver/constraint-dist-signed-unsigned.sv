// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// The unsigned comparison domain crosses the signed boundary. Wider
// unsigned items zero-extend the variable (IEEE 1800-2023 18.5.3, 11.8.2).
module top;
  class C;
    rand bit signed [3:0] x, y;
    bit [5:0] upper = 15;
    constraint c {
      x dist {[4'd7:4'd9] := 1, 4'd1 := 0};
      y dist {[6'd14:upper] :/ 2, 6'd2 := 1};
    }
  endclass
  C c = new;
  bit [15:0] xs, ys;
  int bad;
  initial begin
    repeat (96) begin
      if (!c.randomize()) bad++;
      xs[c.x[3:0]] = 1;
      ys[c.y[3:0]] = 1;
    end
    c.x = 3;
    c.y = 4;
    if (c.randomize() with { x == 1; } || c.x != 3 || c.y != 4)
      bad++;
    $display("bad=%0d x=%h y=%h", bad, xs, ys);
    // CHECK: bad=0 x=0380 y=c004
  end
endmodule
