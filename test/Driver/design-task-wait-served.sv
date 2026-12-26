// RUN: talos -O0 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=BATCHES < %t.log

// Compiled code commits the registers of a clock edge in one batch. A process
// that `fork` starts during the run is bytecode; it doesn't stop the batches
// while the plan reports each event that it waits for (IEEE 1800-2023 9.4.2).
// One of them waits to the end. All 400 edges have their batch, also the 350
// after the fork.
// BATCHES: aot_nba_batches=400

// Bit 5 rises and falls within one time step (4.6(b), 10.4.2): each wait that
// includes it ends once, and sees the last value. Bit 4 has no event.
// CHECK: 505 high 00000000
// CHECK: 505 middle 00000000
// CHECK: 505 rise 00000000
// CHECK: 505 fall 00000000
// CHECK-NOT: bit 4
// CHECK: 515 r 52
// CHECK: 535 clock 53
// CHECK: 595 wait 60
// CHECK: 4000 end 144 14110044
module design_task_wait_served;
  bit clk;
  int n;
  logic [7:0] q, r;
  logic [31:0] lfsr[16];
  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;
  // Bit 5 rises and falls within one time step.
  always @(posedge clk) begin
    q[5] <= 1;
    q[5] <= 0;
  end
  always @(posedge clk) r <= r + 1;
  for (genvar i = 0; i < 16; i++) begin : lane
    initial lfsr[i] = i + 1;
    always @(posedge clk)
      lfsr[i] <= {lfsr[i][30:0], lfsr[i][31] ^ lfsr[i][21] ^ lfsr[i][1]};
  end
  initial begin
    q = 0;
    r = 0;
  end
  always @(posedge clk)
    if (n == 50)
      fork
        begin @(q[7:4]); $display("%0t high %b", $time, q); end
        begin @(q[5:2]); $display("%0t middle %b", $time, q); end
        begin @(posedge q[5]); $display("%0t rise %b", $time, q); end
        begin @(negedge q[5]); $display("%0t fall %b", $time, q); end
        begin @(q[4]); $display("%0t bit 4 %b", $time, q); end
        begin @(posedge r[2]); $display("%0t r %0d", $time, r); end
`ifdef UNSERVED
        begin @(posedge clk iff r[7]); $display("%0t iff %0d", $time, r); end
`endif
        begin repeat (3) @(posedge clk); $display("%0t clock %0d", $time, r); end
        begin wait (n == 60); $display("%0t wait %0d", $time, n); end
      join_none
  initial #4000 begin
    $display("%0t end %0d %h", $time, r, lfsr[3]);
    $finish(0);
  end
endmodule
