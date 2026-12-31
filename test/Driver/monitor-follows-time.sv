// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck --implicit-check-not='{{^[A-Z]+ }}' %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck --implicit-check-not='{{^[A-Z]+ }}' %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck --implicit-check-not='{{^[A-Z]+ }}' %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck --implicit-check-not='{{^[A-Z]+ }}' %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck --implicit-check-not='{{^[A-Z]+ }}' %s

// IEEE 1800-2023 21.2.3: a monitor displays at the end of each time step that
// changes the value of an argument. That of $sampled follows a step later
// (16.5.1), that of $past at the step after a clock tick (16.9.3), and that of
// an expression with $time with the time, also when nothing that the argument
// reads differs at the end of any step. Only an argument that is $time itself
// causes no display.
module top;
  bit clk;
  always #5 clk = !clk;
  int x, count;
  event e;
  always @(posedge clk) count <= count + 1;

  function automatic int now();
    return int'($time);
  endfunction

  initial begin
    $fmonitor(1, "S %0d %0d", $time, $sampled(x));
    $fmonitor(1, "P %0d %0d", $time, $past(x, 1, , @(posedge clk)));
    $fmonitor(1, "C %0d %0d", $time, $sampled(count));
    $fmonitor(1, "E %0d %b", $time, e.triggered);
    $fmonitor(1, "T %0d %0d", x, x + $time);
    $fmonitor(1, "N %0d", now());
    #1 x = 7;
    #1 x = 3;
    x = 7;
    #1 ->e;
    #9 $finish(0);
  end
endmodule

// CHECK-DAG: S 0 0
// CHECK-DAG: P 0 0
// CHECK-DAG: C 0 0
// CHECK-DAG: E 0 0
// CHECK-DAG: T 0 0
// CHECK-DAG: N 0
// CHECK-DAG: T 7 8
// CHECK-DAG: N 1
// CHECK-DAG: S 2 7
// CHECK-DAG: T 7 9
// CHECK-DAG: N 2
// CHECK-DAG: E 3 1
// CHECK-DAG: T 7 10
// CHECK-DAG: N 3
// CHECK-DAG: E 5 0
// CHECK-DAG: T 7 12
// CHECK-DAG: N 5
// CHECK-DAG: C 10 1
// CHECK-DAG: P 10 7
// CHECK-DAG: T 7 17
// CHECK-DAG: N 10
