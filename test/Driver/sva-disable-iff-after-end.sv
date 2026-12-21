// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12: a disable condition counts from the start of an
// attempt to its end, both in the Observed region. One that becomes true in
// the Reactive region of the same time step comes after the attempts below
// ended, so their results are reported. One that becomes true before Observed
// disables them.
module top;
  bit clk, off_expect, off_program, off_action, off_active;
  bit a, b;
  int one_pass, one_fail, two_pass, two_fail, first, active;
  int program_fail;

  assert property (@(posedge clk) 1) begin
    first++;
    off_action = 1;
    off_action = 0;
  end
  one: assert property (@(posedge clk) disable iff (off_action) 1)
    one_pass++; else one_fail++;
  two: assert property (@(posedge clk) disable iff (off_program) a |=> b)
    two_pass++; else two_fail++;
  during: assert property (@(posedge clk) disable iff (off_active) 1)
    active++; else active++;

  always @(posedge clk) begin
    off_active <= 1;
    off_active <= #1 0;
  end

  program p;
    late: assert property (@(posedge clk) disable iff (off_program) 0)
      else program_fail++;
    initial begin
      // The attempt of `two` from the first clock ends at the second one, and
      // the attempt it starts there is disabled.
      repeat (2) @(posedge clk);
      off_program = 1;
      off_program = 0;
      #100;
    end
  endprogram

  initial begin
    a = 1;
    repeat (3) begin
      #5 clk = 1;
      #5 clk = 0;
    end
    // CHECK: first=3 one=3/0 two=0/1 active=0 program=3
    $display("first=%0d one=%0d/%0d two=%0d/%0d active=%0d program=%0d", first,
             one_pass, one_fail, two_pass, two_fail, active, program_fail);
    $finish;
  end
endmodule
