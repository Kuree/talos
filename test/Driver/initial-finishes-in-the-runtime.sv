// RUN: talos -O2 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O2 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.1: an initial procedure executes once. The signals that
// these procedures wait for go on changing after they have finished with a
// statement that needs the runtime. A later change does nothing.
// CHECK: end n=8 done=5 15 35
module initial_finishes_in_the_runtime;
  bit clk;
  bit [3:0] n;
  int change, second, rise;
  event e;
  class C; endclass
  C c;
  always #5 clk = ~clk;
  always_ff @(posedge clk) n <= n + 1;
  initial begin
    @(n);
    change = $time;
    ->e;
  end
  initial begin
    @(posedge clk);
    @(posedge clk);
    second = $time;
    ->>e;
  end
  initial begin
    @(posedge n[2]);
    rise = $time;
    c = new;
  end
  initial begin
    #2000 $display("end n=%0d done=%0d %0d %0d", n, change, second, rise);
    $finish(0);
  end
endmodule
