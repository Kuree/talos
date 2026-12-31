// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2, 10.3.2, 16.5.1, 16.9.3: combinational and
// continuous readers of sampled values wake only when a sample value they
// read actually changes, not on every tick of a sampler.
module top;
  bit c;
  int a, b;
  int k = 7;
  int runs_k, runs_a, runs_b, runs_star, runs_assign;
  int yk, ya, yb, ys;
  event ev;

  always #5 c = !c;

  function automatic int count_fn(int v);
    runs_assign++;
    return v;
  endfunction

  wire [31:0] wa = count_fn($past(k, 1, , @(posedge c)));

  always_comb begin
    yk = $past(k, 1, , @(posedge c));
    runs_k++;
    ->ev;
  end

  always_comb begin
    ya = $past(a, 1, , @(posedge c));
    runs_a++;
  end

  always_comb begin
    yb = $past(b, 1, , @(posedge c));
    runs_b++;
  end

  always @* begin
    ys = $past(k, 1, , @(posedge c));
    runs_star++;
  end

  int ev_hits;
  always @(ev) ev_hits++;

  initial begin
    // Change `a` before posedge c at t=5; $past(a) stays 0 until after t=5.
    #2 a = 3;
    // Wait past t=5 (a=3 sampled -> ya wakes once) and t=15 (a still 3 -> no wake).
    #20;
    // Change `a` without a clock edge after t=25, then change back before t=35.
    #1 a = 9;
    #1 a = 3;
    #24;
    $display("k=%0d/%0d ev=%0d a=%0d/%0d b=%0d/%0d star=%0d assign=%0d wa=%0d",
             yk, runs_k, ev_hits, ya, runs_a, yb, runs_b, runs_star,
             runs_assign, wa);
    $finish(0);
  end
endmodule

// CHECK: k=7/1 ev=1 a=3/2 b=0/1 star=0 assign=1 wa=7
