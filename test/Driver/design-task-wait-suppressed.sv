// RUN: talos -O0 --vpi=off --debug-check-wakeups %s -o %t.4
// RUN: %t.4 > %t.4.out
// RUN: FileCheck %s < %t.4.out
// RUN: talos -O3 --vpi=off --two-state --debug-check-wakeups %s -o %t.2
// RUN: %t.2 > %t.2.out
// RUN: FileCheck %s < %t.2.out

// Two assignments by <= in one time step change bit 5 of each register and
// change it back at every clock edge. That is an event (IEEE 1800-2023 4.6(b),
// 9.4.2), except while something keeps the assignments from taking effect or
// from being a change. --debug-check-wakeups must know the difference: it stops
// a simulation in which an event is lost, and only such a one.
module design_task_wait_suppressed;
  bit clk;
  int n;
  bit [7:0] free, forced, assigned;
  bit [199:0] wide;
  bit signed [63:0] number;
  string text = "a";
  int bank[16];
  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;
  for (genvar i = 0; i < 16; i++)
    always @(posedge clk) bank[i] <= bank[i] + i;
  always @(posedge clk) begin
    free <= 32;
    free <= 0;
  end
  always @(posedge clk) begin
    forced <= 32;
    forced <= 0;
  end
  always @(posedge clk) begin
    assigned <= 32;
    assigned <= 0;
  end
  always @(posedge clk) begin
    wide <= 200'h20 << 128;
    wide <= 0;
  end
  // The top bit alone tells the zeros of a real apart, but not these two.
  always @(posedge clk) begin
    number <= 64'h8000_0000_0000_0000;
    number <= 0;
  end
  // Two strings with the same characters are equal, wherever they are.
  always @(posedge clk) begin
    text <= $sformatf("a");
    text <= "a";
  end
  initial begin
    #8 force forced = 0;
    assign assigned = 0;
    force wide = 0;
    // The assignments of the edge at 35 are made after the release in Active.
    #22 release forced;
    #10 deassign assigned;
    #10 release wide;
  end
  process p, s;
  int t[string];
  // No event of `free[4]` or `text`.
  // CHECK: assigned=45 forced=35 free=25 iff=35 number=15 resumed=61 suspended=85 wide=55{{ $}}
  initial #11 fork
    begin @(free[5]); @(free[5]); t["free"] = $time; end
    begin @(forced[5]); t["forced"] = $time; end
    begin @(assigned); t["assigned"] = $time; end
    begin @(wide[133]); t["wide"] = $time; end
    begin @(number); t["number"] = $time; end
    begin @(free[4]); t["bit"] = $time; end
    begin @(text); t["text"] = $time; end
    begin @(posedge n[2] iff clk); t["iff"] = $time; end
    // It waits for an event with a condition, and then for nothing (9.7).
    begin
      p = process::self();
      @(posedge clk iff n[0]);
      p.suspend();
      t["resumed"] = $time;
    end
    // Events that occur while it is suspended do not count.
    begin
      s = process::self();
      repeat (3) @(free[5]);
      t["suspended"] = $time;
    end
    begin #1 s.suspend(); #45 s.resume(); end
    begin #50 p.resume(); end
  join_none
  initial #101 begin
    foreach (t[name]) $write("%s=%0d ", name, t[name]);
    $display;
    $finish(0);
  end
endmodule
