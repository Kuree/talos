// RUN: talos --std=1800-2023 --vpi=off -O3 %s -o %t && %t | FileCheck %s --match-full-lines
// RUN: talos --std=1800-2023 --vpi=off -O0 %s -o %t && %t | FileCheck %s --match-full-lines
// RUN: talos --std=1800-2023 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --match-full-lines

// A function that reads a formal passed by reference reads the variable that
// the call names, at that time (IEEE 1800-2023 13.5.2). At 15, `x <= 1` takes
// effect before `y <= 1` does (4.6), and the disable condition is true in
// between. That disables the attempt from 5, which ends at 15 (16.12). The
// attempts from 15 and 25 fail at 25 and 35.
module checker_module(input bit clk, input var bit off);
  function automatic bit value_of(const ref bit v);
    return v;
  endfunction
  int fails, never;
  assert property (@(posedge clk) disable iff (off) 1 |=> 1) else never++;
  assert property (@(posedge clk)
      disable iff (value_of(top.x) && !value_of(top.y)) 1 |=> 0)
    else fails++;
endmodule

module top;
  bit clk, x, y, go;
  int ticks, last;
  checker_module c(clk, 1'b0);

  always #5 clk = !clk;
  always @(go) y <= 1;
  for (genvar i = 0; i < 8; i++) begin : counters
    int count;
    always @(posedge clk) count <= count + 1;
  end
  initial fork
    forever @(posedge clk) begin
      ticks <= ticks + 1;
      last <= ticks;
      if (ticks == 1) begin
        x <= 1;
        go = 1;
      end
    end
  join_none
  initial #40 begin
    $display("%0d %0d", c.fails, c.never);
    $finish(0);
  end
endmodule

// CHECK: 2 0
