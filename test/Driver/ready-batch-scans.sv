// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: talos -O3 %t/clock.sv -o %t/clock
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/clock 2>&1 | FileCheck %s --check-prefix=CLOCK
// RUN: talos -O3 %t/zero.sv -o %t/zero
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/zero 2>&1 | FileCheck %s --check-prefix=ZERO

// Processes that become ready together run in their order without a new look at
// all of them after each one (IEEE 1800-2023 4.4, 4.5). A process that waits
// for #0 joins them and stays ready until its region is promoted (4.4.2.3).

// CLOCK: count 100 800
// CLOCK: talos-signal-diagnostics
// CLOCK-SAME: candidate_scans={{[0-9]?[0-9]?[0-9]}} {{.*}}
// ZERO: count 100 1600
// ZERO: talos-signal-diagnostics
// ZERO-SAME: candidate_scans={{[0-9]?[0-9]?[0-9]?[0-9]}} {{.*}}

//--- clock.sv
module top;
  bit c;
  int q, z[8];
  always #5 c = !c;
  always @(posedge c) q <= q + 1;
  for (genvar i = 0; i < 8; i++)
    initial forever begin
      @(posedge c);
      z[i]++;
    end
  initial #1001 begin
    $display("count %0d %0d", q, z.sum());
    $finish(0);
  end
endmodule

//--- zero.sv
module top;
  bit c;
  int q, z[16];
  always #5 c = !c;
  always @(posedge c) q <= q + 1;
  for (genvar i = 0; i < 16; i++)
    always @(posedge c) begin
      repeat (1) #0;
      z[i]++;
    end
  initial #1001 begin
    $display("count %0d %0d", q, z.sum());
    $finish(0);
  end
endmodule
