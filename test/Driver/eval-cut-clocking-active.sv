// RUN: talos -O3 --vpi=off --nba-queue=generic %s -o %t && %t | FileCheck %s

// The runtime runs the forked process while the compiled schedule prepares its
// commit at the clock edge. The change of a makes the compiled counter ready,
// which runs before the process goes on after #0 (IEEE 1800-2023 4.4.2.3). The
// commit of b follows, and the Observed sample of n has both changes (14.13).
module top;
  bit clk, a, b;
  int n, first, ticks;
  always #5 clk = ~clk;
  always @(posedge clk) ticks <= ticks + 1;
  always @(a or b) n++;
  clocking cb @(posedge clk);
    input #0 n, ticks;
  endclocking
  initial fork begin
    @(posedge clk);
    a = 1;
    #0 first = n;
    b <= 1;
  end join_none
  initial begin
    @(cb);
    $display("sample=%0d ticks=%0d first=%0d", cb.n, cb.ticks, first);
    #1 $display("n=%0d", n);
    $finish;
  end
endmodule
// CHECK: sample=2 ticks=1 first=1{{$}}
// CHECK-NEXT: n=2{{$}}
