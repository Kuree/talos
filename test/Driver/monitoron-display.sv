// RUN: talos -O3 %s -o %t
// RUN: %t > %t.out
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 21.2.3: a call to $monitoron displays immediately, whether or
// not a value changed, and before the statement that follows it. The $monitor
// then reports changes made from there on at the end of the time step.
module top;
  logic clk = 0;
  logic [7:0] q = 0;
  int m, n;

  function automatic int twice(int x);
    return 2 * x;
  endfunction
  function void on();
    $monitoron;
  endfunction

  always #5 clk = ~clk;
  // The display reads the variable that this process just wrote.
  always_ff @(posedge clk) begin
    q <= q + 1;
    if (q == 1) begin
      n = n + 3;
      $monitoron;
      $display("always n=%0d", n);
      n = n + 100;
    end
  end

  initial begin
    // Without a $monitor there is nothing to display.
    $monitoron;
    $display("start");
    $monitor("monitor t=%0t m=%0d n=%0d", $time, m, twice(n));
    $monitoron;
    $display("same step");
    #1 $monitoroff;
    #1 $display("unchanged");
    $monitoron;
    m = 1;
    $display("changed after");
    #1 $monitoroff;
    m = 2;
    #1 $display("changed while off");
    on();
    $display("function");
    #20 $finish;
  end

  final begin
    m = 7;
    $monitoron;
    m = 8;
    $monitoron;
    $display("final");
  end
endmodule

program p;
  initial begin
    #6 $display("program");
    $monitoron;
    $display("program end");
    // The simulation would end with the program (24.3).
    #100;
  end
endprogram

// CHECK: start
// CHECK-NEXT: monitor t=0 m=0 n=0
// CHECK-NEXT: same step
// CHECK-NEXT: unchanged
// CHECK-NEXT: monitor t=2 m=0 n=0
// CHECK-NEXT: changed after
// CHECK-NEXT: monitor t=2 m=1 n=0
// CHECK-NEXT: changed while off
// CHECK-NEXT: monitor t=4 m=2 n=0
// CHECK-NEXT: function
// CHECK-NEXT: program
// CHECK-NEXT: monitor t=6 m=2 n=0
// CHECK-NEXT: program end
// CHECK-NEXT: monitor t=15 m=2 n=6
// CHECK-NEXT: always n=3
// CHECK-NEXT: monitor t=15 m=2 n=206
// CHECK-NEXT: monitor t=24 m=7 n=206
// CHECK-NEXT: monitor t=24 m=8 n=206
// CHECK-NEXT: final
// CHECK-NOT: monitor
