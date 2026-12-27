// RUN: talos --std=1800-2023 --vpi=off -O0 -emit-sim %s -o %t.mlir && FileCheck %s --check-prefix=IR --input-file=%t.mlir
// RUN: talos --std=1800-2023 --vpi=off -O3 %s -o %t && %t | FileCheck %s --match-full-lines
// RUN: talos --std=1800-2023 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12: the disable condition counts from the start of an
// attempt in the Observed region to its end, with current values. An attempt
// that ends in the evaluation that starts it is disabled only by a condition
// that is true there: no process watches the condition for it. An attempt
// that ends one tick later is disabled by every pulse in between.

// IR: simulation.func private @{{.+}}$concurrent_cancel
// IR-NOT: simulation.func private @{{.+}}$concurrent_cancel

module top;
  bit clk, off, never;
  wire net_off;
  int one, wired, called, two;
  assign net_off = off;

  function automatic bit is_off(bit value);
    return value;
  endfunction

  always #5 clk = !clk;

  assert property (@(posedge clk) disable iff (off) never) else one++;
  assert property (@(posedge clk) disable iff (net_off) 1 |-> never)
    else wired++;
  assert property (@(posedge clk) disable iff (is_off(off) && !never) never)
    else called++;
  assert property (@(posedge clk) disable iff (off) 1 |=> never) else two++;

  initial begin
    // 5: no pulse, the first attempts fail.
    // 15: a pulse before Observed disables no attempt that starts here, but
    // the one of `two` from 5.
    #15 off = 1;
    #0 off = 0;
    // 25: true in Observed.
    #10 off <= 1;
    #1 off = 0;
    // 35: true when values are sampled, false in Observed.
    #7 off = 1;
    #2 off = 0;
    // Between 35 and 45: too late for the attempts of one tick from 35.
    #2 off = 1;
    #1 off = 0;
    // 45 and 55: no pulse.
    #20 $display("%0d %0d %0d %0d", one, wired, called, two);
    $finish(0);
  end
endmodule

// one, wired and called fail at 5, 15, 35, 45 and 55. The attempts of `two`
// fail at 55 only: those from 5, 15, 25 and 35 are disabled.
// CHECK: 5 5 5 1
